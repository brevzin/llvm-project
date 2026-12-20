//===- SemaPlaceSets.cpp - Experimental checked borrows -------------------===//
// Copyright Jump Trading LLC
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

#include "clang/AST/Attr.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/ExprCXX.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Sema/Sema.h"
#include "clang/Sema/SemaDiagnostic.h"
#include "llvm/ADT/ScopeExit.h"
#include <map>

using namespace clang;

namespace {
// Library assumptions for the experiment are deliberately narrow. In particular
// a vector of arbitrary T could call user code during clear or reallocation.
bool stdSpecialization(QualType T, StringRef Name) {
  const auto *D = dyn_cast_or_null<ClassTemplateSpecializationDecl>(
      T.getNonReferenceType()->getAsCXXRecordDecl());
  if (!D || !D->isInStdNamespace() || D->getName() != Name ||
      !D->getASTContext().getSourceManager().isInSystemHeader(D->getLocation()))
    return false;
  const auto &Args = D->getTemplateArgs();
  if (!Args.size() || Args[0].getKind() != TemplateArgument::Type)
    return false;
  QualType Elem = Args[0].getAsType();
  if (Name == "__wrap_iter")
    return Elem->isPointerType() &&
           Elem->getPointeeType()->isSpecificBuiltinType(BuiltinType::Int);
  if (!Elem->isSpecificBuiltinType(BuiltinType::Int))
    return false;
  return Name != "vector" ||
         (Args.size() == 2 && Args[1].getKind() == TemplateArgument::Type &&
          stdSpecialization(Args[1].getAsType(), "allocator"));
}

bool handle(QualType T) {
  T = T.getNonReferenceType();
  return T->isPointerType() || stdSpecialization(T, "__wrap_iter");
}

bool supportedHandle(QualType T) {
  T = T.getNonReferenceType();
  return stdSpecialization(T, "__wrap_iter") ||
         (T->isPointerType() && T->getPointeeType()->isIntegerType());
}

bool region(QualType T, StringRef Name) {
  if (stdSpecialization(T, "vector"))
    return Name == "elements";
  const auto *D = T.getNonReferenceType()->getAsCXXRecordDecl();
  if (!D || !D->hasDefinition())
    return false;
  D = D->getDefinition();
  for (auto *F : D->fields())
    if (F->getName() == Name)
      return false;
  for (auto *A : D->specific_attrs<LifetimeRegionAttr>())
    if (A->getRegion()->isStr(Name))
      return true;
  return false;
}

// The attribute parser preserved token boundaries. Resolve roots to parameter
// numbers, not caller spellings. No C++ lookup or evaluation in a contract.
struct Path {
  unsigned Param;
  bool Origin = false;
  StringRef Region;
};
struct Contract {
  SmallVector<Path, 2> From, Kills;
  SmallVector<std::pair<Path, Path>, 1> Separate, Same;
  bool Trusted = false;
  bool Contextual = false;

  bool parse(const FunctionDecl *F, StringRef Text) {
    auto word = [&]() { return Text.split(' ').first; };
    auto take = [&](StringRef S) {
      if (word() != S || Text.empty())
        return false;
      Text = Text.split(' ').second;
      return true;
    };
    auto path = [&](Path &P) {
      P.Origin = Text.consume_front("origin ( ");
      for (P.Param = 0; P.Param < F->getNumParams(); ++P.Param) {
        const auto *V = F->getParamDecl(P.Param);
        if (!V->getIdentifier() || !take(V->getName()))
          continue;
        if (P.Origin)
          return handle(V->getType()) && take(")");
        if (take(".")) {
          P.Region = word();
          return region(V->getType(), P.Region) && take(P.Region);
        }
        return V->getType()->isReferenceType() || handle(V->getType());
      }
      return false;
    };
    if (Text.empty())
      return true;
    if (take("contextual")) {
      Contextual = true;
      return Text.empty() && F->getReturnType()->isVoidType();
    }
    do {
      if (!Trusted && take("trusted")) {
        Trusted = true;
        continue;
      }
      StringRef Op = word();
      if (!take(Op) || !take("("))
        return false;
      if (Op == "from" || Op == "invalidates") {
        do {
          Path P;
          if (!path(P))
            return false;
          if (Op == "from") {
            const auto *V = F->getParamDecl(P.Param);
            if (!P.Origin &&
                (!V->getType()->isReferenceType() || handle(V->getType())))
              return false;
            From.push_back(P);
          } else {
            if (P.Region.empty())
              return false;
            Kills.push_back(P);
          }
        } while (take(","));
      } else if (Op == "same_sequence" || Op == "disjoint") {
        Path A, B;
        if (!path(A) || !take(",") || !path(B))
          return false;
        (Op == "same_sequence" ? Same : Separate).emplace_back(A, B);
      } else
        return false;
      if (!take(")"))
        return false;
    } while (take(","));
    return Text.empty();
  }
};

// A root is a variable (possibly a symbolic input) or a temporary. Incoming
// denotes the loan carried by a handle parameter, not its local storage.
struct Place {
  const VarDecl *Root = nullptr;
  const Expr *Temporary = nullptr;
  const FieldDecl *Field = nullptr;
  StringRef Region;
  bool Incoming = false;

  bool operator==(const Place &P) const {
    return Root == P.Root && Temporary == P.Temporary && Field == P.Field &&
           Region == P.Region && Incoming == P.Incoming;
  }
  bool external() const {
    return Incoming || (isa_and_nonnull<ParmVarDecl>(Root) &&
                        Root->getType()->isReferenceType());
  }
  bool contains(const Place &P) const {
    return Root == P.Root && Temporary == P.Temporary &&
           Incoming == P.Incoming && (!Field || Field == P.Field) &&
           (Region.empty() || Region == P.Region);
  }
};

struct Value {
  SmallVector<Place, 2> Sources;
  // A stable reference can select one of several owners. Equal may-sets
  // alone do not imply that two positions have the same sequence.
  const VarDecl *Selection = nullptr;
  SourceLocation Dead;
  const LambdaExpr *Callback = nullptr;

  Value() = default;
  explicit Value(Place P) : Sources{P} {}
  bool operator==(const Value &V) const {
    return Sources == V.Sources && Selection == V.Selection && Dead == V.Dead &&
           Callback == V.Callback;
  }
  void merge(const Value &V) {
    if (Sources.empty()) {
      *this = V;
      return;
    }
    for (Place P : V.Sources)
      if (!llvm::is_contained(Sources, P))
        Sources.push_back(P);
    if (!Dead.isValid())
      Dead = V.Dead;
    if (Selection != V.Selection)
      Selection = nullptr;
  }
  Value project(StringRef R) const {
    Value Result = *this;
    for (Place &P : Result.Sources)
      P.Region = R;
    return Result;
  }
};

using State = std::map<const VarDecl *, Value>;
using Contracts = llvm::DenseMap<const FunctionDecl *, Contract>;

class Checker {
  Sema &S;
  const Contracts &Specs;
  const FunctionDecl *Function;
  const Contract &Spec;
  SmallVector<Value, 4> Inputs;
  State Slots;
  // A reference to an iterator designates the slot, not a copy of the loan.
  llvm::DenseMap<const VarDecl *, const VarDecl *> Aliases;
  bool Failed = false;
  unsigned Steps = 0;
  unsigned Mutations = 0;
  unsigned LoopDepth = 0;
  SmallVector<SourceLocation, 2> Calls;

  void error(SourceLocation Loc, const Twine &Message) {
    if (Failed)
      return;
    Failed = true;
    S.Diag(Loc, diag::err_place_set) << Message.str();
    for (SourceLocation Call : llvm::reverse(Calls))
      S.Diag(Call, diag::note_place_set) << "in checked call here";
  }
  Value unsupported(const Stmt *E) {
    error(E->getBeginLoc(), Twine("unsupported ") + E->getStmtClassName());
    return {};
  }
  void use(const Value &V, SourceLocation Loc) {
    if (V.Dead.isValid() && !Failed) {
      error(Loc, "use of invalidated borrow");
      S.Diag(V.Dead, diag::note_place_set) << "borrow invalidated here";
    }
  }
  static Value bind(const Path &P, ArrayRef<Value> Args) {
    const Value &V = Args[P.Param];
    return P.Region.empty() ? V : V.project(P.Region);
  }
  bool same(const Value &A, const Value &B) const {
    if (A.Sources.empty() || B.Sources.empty())
      return false;
    if (A.Sources == B.Sources &&
        (A.Sources.size() == 1 || (A.Selection && A.Selection == B.Selection)))
      return true;
    for (auto &[X, Y] : Spec.Same) {
      auto L = bind(X, Inputs), R = bind(Y, Inputs);
      if ((A == L && B == R) || (A == R && B == L))
        return true;
    }
    return false;
  }
  bool overlaps(Place A, Place B) const {
    if (A.Root == B.Root && A.Temporary == B.Temporary)
      return A.contains(B) || B.contains(A);
    if (!A.external() || !B.external())
      return false;
    for (auto &[X, Y] : Spec.Separate) {
      Place L = bind(X, Inputs).Sources.front(),
            R = bind(Y, Inputs).Sources.front();
      if ((L.contains(A) && R.contains(B)) || (L.contains(B) && R.contains(A)))
        return false;
    }
    return true;
  }
  // May-alias is enough to invalidate, but not enough to justify a contract.
  // In particular, from(v) must not conceal a dependency on v.elements.
  bool covered(Place P, ArrayRef<Path> Allowed) const {
    for (const Path &X : Allowed)
      if (bind(X, Inputs).Sources.front() == P)
        return true;
    return false;
  }
  void kill(const Value &V, SourceLocation Loc) {
    ++Mutations;
    for (Place K : V.Sources) {
      if (K.external() && !covered(K, Spec.Kills))
        error(Loc, "invalidation is not covered by the function contract");
      for (auto &[D, Loan] : Slots) {
        if (Loan.Dead.isValid())
          continue;
        for (Place P : Loan.Sources) {
          // Invalidating an interior doesn't invalidate its owner.
          if (!K.Region.empty() && P.Region.empty() && !P.Incoming && P.Root &&
              stdSpecialization(P.Root->getType(), "vector"))
            continue;
          if (K.contains(P) || (K.Root != P.Root && overlaps(K, P))) {
            Loan.Dead = Loc;
            break;
          }
        }
      }
    }
  }
  void expire(const VarDecl *Root, SourceLocation Loc) {
    for (auto &[D, V] : Slots)
      for (Place P : V.Sources)
        if (P.Root == Root && !P.external() && !V.Dead.isValid())
          V.Dead = Loc;
  }
  const VarDecl *slot(const Expr *E) const {
    if (auto *Ref = dyn_cast<DeclRefExpr>(E->IgnoreParenImpCasts()))
      if (auto *D = dyn_cast<VarDecl>(Ref->getDecl())) {
        if (auto *Alias = Aliases.lookup(D))
          return Alias;
        return D;
      }
    return nullptr;
  }
  Value assign(const Expr *LHS, const Expr *RHS) {
    Value V = eval(RHS);
    if (!handle(LHS->getType()))
      return eval(LHS); // Built-in assignment yields the left-hand lvalue.
    const auto *D = slot(LHS);
    if (!D || !Slots.count(D) || D->getType()->isReferenceType() ||
        V.Sources.empty()) {
      error(LHS->getExprLoc(), "unmodeled write through a borrow slot");
      return {};
    }
    ++Mutations;
    Slots[D] = V;
    return V;
  }

  Value eval(const Expr *E);
  Value call(const CallExpr *E);
  void declare(const VarDecl *V);
  bool statement(const Stmt *St);
  void contextual(const FunctionDecl *F, const CallExpr *E,
                  ArrayRef<Value> Args);

public:
  Checker(Sema &S, const Contracts &Specs, const FunctionDecl *F,
          const Contract &C)
      : S(S), Specs(Specs), Function(F), Spec(C) {}
  void run() {
    for (auto *P : Function->parameters()) {
      Place Root{P};
      Root.Incoming = handle(P->getType());
      Inputs.emplace_back(Root);
      if (Root.Incoming || P->getType()->isReferenceType())
        Slots[P] = Inputs.back();
    }
    statement(Function->getBody());
  }
};

Value Checker::eval(const Expr *E) {
  if (!E || Failed)
    return {};
  if (++Steps > 100000) {
    error(E->getExprLoc(), "analysis step limit exceeded");
    return {};
  }
  if (auto *D = dyn_cast<DeclRefExpr>(E)) {
    const auto *V = slot(D);
    if (!V || !V->hasLocalStorage())
      return unsupported(E);
    if (auto I = Slots.find(V); I != Slots.end()) {
      use(I->second, E->getExprLoc());
      return I->second;
    }
    if (handle(V->getType()) || V->getType()->isReferenceType())
      return unsupported(E);
    return Value(Place{V});
  }
  if (auto *M = dyn_cast<MemberExpr>(E)) {
    auto *Field = dyn_cast<FieldDecl>(M->getMemberDecl());
    if (!Field || M->isArrow() || Field->getType()->isReferenceType() ||
        handle(Field->getType()) || Field->getParent()->isUnion())
      return unsupported(E);
    Value V = eval(M->getBase());
    for (Place &P : V.Sources) {
      if (P.Field || !P.Region.empty())
        return unsupported(E);
      P.Field = Field;
    }
    return V;
  }
  if (auto *M = dyn_cast<MaterializeTemporaryExpr>(E)) {
    Value V = eval(M->getSubExpr());
    if (handle(M->getType()))
      return V;
    return Value(Place{dyn_cast_or_null<VarDecl>(M->getExtendingDecl()), M});
  }
  if (auto *C = dyn_cast<ExprWithCleanups>(E))
    return eval(C->getSubExpr());
  if (auto *B = dyn_cast<CXXBindTemporaryExpr>(E)) {
    // A lifetime-extended aggregate temporary can run an arbitrary destructor
    // without any constructor or explicit call appearing in its initializer.
    if (!stdSpecialization(B->getType(), "vector"))
      return unsupported(E);
    return eval(B->getSubExpr());
  }
  if (auto *P = dyn_cast<ParenExpr>(E))
    return eval(P->getSubExpr());
  if (auto *C = dyn_cast<ImplicitCastExpr>(E)) {
    switch (C->getCastKind()) {
    case CK_NoOp:
    case CK_ConstructorConversion:
    case CK_LValueToRValue:
    case CK_IntegralCast:
    case CK_IntegralToBoolean:
      return eval(C->getSubExpr());
    default:
      return unsupported(E);
    }
  }
  if (auto *C = dyn_cast<CXXConstructExpr>(E)) {
    if (stdSpecialization(C->getType(), "__wrap_iter") &&
        C->getNumArgs() == 1 && handle(C->getArg(0)->getType()))
      return eval(C->getArg(0));
    if (stdSpecialization(C->getType(), "vector") &&
        (C->isStdInitListInitialization() || C->getNumArgs() == 0)) {
      for (auto *A : C->arguments())
        eval(A);
      return {};
    }
    if (C->getConstructor()->isTrivial() && !C->getNumArgs() &&
        C->getConstructor()->getParent()->hasTrivialDestructor())
      return {};
    return unsupported(E);
  }
  if (auto *L = dyn_cast<CXXStdInitializerListExpr>(E))
    return eval(L->getSubExpr());
  if (auto *L = dyn_cast<InitListExpr>(E)) {
    for (auto *A : L->inits())
      eval(A);
    return {};
  }
  if (auto *C = dyn_cast<ConditionalOperator>(E)) {
    eval(C->getCond());
    unsigned Before = Mutations;
    Value Result = eval(C->getTrueExpr());
    Value Other = eval(C->getFalseExpr());
    if (Before != Mutations ||
        ((C->isGLValue() || handle(C->getType())) &&
         (Result.Sources.empty() || Other.Sources.empty())))
      return unsupported(E);
    Result.merge(Other);
    return Result;
  }
  if (auto *L = dyn_cast<LambdaExpr>(E)) {
    for (auto &C : L->captures())
      if (C.getCaptureKind() != LCK_ByRef || L->isInitCapture(&C))
        return unsupported(E);
    Value V;
    V.Callback = L;
    return V;
  }
  if (auto *C = dyn_cast<CallExpr>(E))
    return call(C);
  if (auto *R = dyn_cast<CXXRewrittenBinaryOperator>(E))
    return eval(R->getSemanticForm());
  if (auto *B = dyn_cast<BinaryOperator>(E)) {
    if (B->getOpcode() == BO_Assign)
      return assign(B->getLHS(), B->getRHS());
    if (!B->isComparisonOp() && !B->isAdditiveOp())
      return unsupported(E);
    unsigned Before = Mutations;
    Value L = eval(B->getLHS());
    Value R = eval(B->getRHS());
    if (Mutations != Before || handle(B->getType()))
      return unsupported(E);
    if (handle(B->getLHS()->getType()) && !same(L, R))
      error(E->getExprLoc(),
            "cannot prove positions belong to the same sequence");
    return {};
  }
  if (auto *U = dyn_cast<UnaryOperator>(E)) {
    if (U->getOpcode() == UO_AddrOf && handle(U->getSubExpr()->getType()))
      return unsupported(E);
    if (U->getOpcode() == UO_LNot || U->getOpcode() == UO_Deref ||
        U->getOpcode() == UO_AddrOf || U->isIncrementDecrementOp())
      return eval(U->getSubExpr());
  }
  if (isa<IntegerLiteral, CXXBoolLiteralExpr, ImplicitValueInitExpr>(E))
    return {};
  return unsupported(E);
}

Value Checker::call(const CallExpr *E) {
  auto *F = E->getDirectCallee();
  if (!F)
    return unsupported(E);
  SourceLocation Loc = E->getExprLoc();
  auto *Op = dyn_cast<CXXOperatorCallExpr>(E);
  auto *Member = dyn_cast<CXXMemberCallExpr>(E);
  if (!Member && !Op &&
      !isa<DeclRefExpr>(E->getCallee()->IgnoreParenImpCasts()))
    return unsupported(E);
  bool Library = S.getSourceManager().isInSystemHeader(F->getLocation());
  if (Library && Op && Op->getOperator() == OO_Equal && Op->getNumArgs() == 2 &&
      stdSpecialization(Op->getArg(0)->getType(), "__wrap_iter"))
    return assign(Op->getArg(0), Op->getArg(1));

  // Do not assume an order among side-effecting arguments. Initially reject
  // nested writes/invalidations rather than evaluating just one permutation.
  unsigned Before = Mutations;
  SmallVector<Value, 4> Args;
  if (Member)
    Args.push_back(eval(Member->getImplicitObjectArgument()));
  for (auto *A : E->arguments())
    Args.push_back(eval(A));
  if (Failed)
    return {};
  if (Before != Mutations)
    return unsupported(E);

  if (Library && Member &&
      stdSpecialization(Member->getImplicitObjectArgument()->getType(),
                        "vector")) {
    Value Elements = Args.front().project("elements");
    StringRef Name = F->getIdentifier() ? F->getName() : StringRef();
    if (Name == "begin" || Name == "end" || Name == "front")
      return Elements;
    if (Name == "empty" || Name == "size")
      return {};
    if (Name == "erase" && Args.size() == 2) {
      if (!same(Args[1], Elements))
        error(Loc, "erase position is not known to belong to this sequence");
      kill(Elements, Loc);
      return Elements;
    }
    if (Name == "clear" || Name == "push_back") {
      kill(Elements, Loc);
      return {};
    }
    return unsupported(E);
  }
  if (Op && !Args.empty()) {
    auto T = Op->getArg(0)->getType();
    if (Library && Op->getOperator() == OO_Subscript &&
        stdSpecialization(T, "vector"))
      return Args[0].project("elements");
    if (Library && stdSpecialization(T, "__wrap_iter")) {
      switch (Op->getOperator()) {
      case OO_Star:
      case OO_PlusPlus:
        return Args[0];
      case OO_EqualEqual:
      case OO_ExclaimEqual:
        if (Args.size() != 2 || !same(Args[0], Args[1]))
          error(Loc, "cannot prove positions belong to the same sequence");
        return {};
      default:
        return unsupported(E);
      }
    }
    if (Op->getOperator() == OO_Call && Args.front().Callback &&
        Args.front().Callback->getCallOperator() == F) {
      contextual(F, E, ArrayRef<Value>(Args).drop_front());
      return {};
    }
  }

  auto I = Specs.find(F);
  if (I == Specs.end()) {
    if (auto *Pattern = F->getTemplateInstantiationPattern())
      I = Specs.find(Pattern);
    if (I == Specs.end() || !I->second.Contextual) {
      error(Loc, "call to '" + F->getNameAsString() +
                     "' has no verified lifetime contract");
      return {};
    }
  }
  const Contract &C = I->second;
  if (C.Contextual) {
    contextual(F, E, Args);
    return {};
  }
  if (Args.size() != F->getNumParams())
    return unsupported(E);
  for (const auto &[X, Y] : C.Separate) {
    Value A = bind(X, Args), B = bind(Y, Args);
    if (A.Sources.empty() || B.Sources.empty())
      return unsupported(E);
    for (Place P : A.Sources)
      for (Place Q : B.Sources)
        if (overlaps(P, Q))
          error(Loc, "cannot prove arguments are disjoint");
  }
  for (const auto &[X, Y] : C.Same)
    if (!same(bind(X, Args), bind(Y, Args)))
      error(Loc, "cannot prove arguments belong to the same sequence");
  for (const Path &P : C.Kills) {
    Value K = bind(P, Args);
    if (K.Sources.empty())
      return unsupported(E);
    kill(K, Loc);
  }
  Value Result;
  for (const Path &P : C.From) {
    Value V = bind(P, Args);
    if (V.Sources.empty())
      return unsupported(E);
    Result.merge(V);
  }
  return Result;
}

// Analyze a small void algorithm in the caller's state. Reference parameters
// and lambda captures designate the caller's slots. Kills must reach both the
// next iteration of the algorithm and the caller's continuation.
void Checker::contextual(const FunctionDecl *F, const CallExpr *E,
                         ArrayRef<Value> Args) {
  SourceLocation Loc = E->getExprLoc();
  if (!F->hasBody() || !F->getReturnType()->isVoidType() || Calls.size() >= 2 ||
      F->getNumParams() != Args.size() || E->getNumArgs() < Args.size()) {
    error(Loc, "unsupported contextual call");
    return;
  }
  unsigned Offset = E->getNumArgs() - Args.size();
  for (unsigned I = 0; I < Args.size(); ++I) {
    auto *P = F->getParamDecl(I);
    QualType T = P->getType();
    if (Slots.count(P) || Aliases.count(P)) {
      error(Loc, "recursive contextual call");
      return;
    }
    if (T->isReferenceType()) {
      auto *D = slot(E->getArg(I + Offset));
      if (!supportedHandle(T) || !D || !Slots.count(D)) {
        error(Loc, "expected a single tracked handle slot");
        return;
      }
      Aliases[P] = D;
    } else if (supportedHandle(T) || Args[I].Callback)
      Slots[P] = Args[I];
    else if (!T->isIntegerType()) {
      error(Loc, "unsupported contextual argument");
      return;
    }
  }
  Calls.push_back(Loc);
  statement(F->getBody());
  Calls.pop_back();
  for (auto *P : F->parameters()) {
    Slots.erase(P);
    Aliases.erase(P);
    expire(P, Loc);
  }
}

// Admit aggregates of independent owners, not aggregates hiding handles,
// nontrivial cleanups, or overlapping storage.
bool supportedObject(QualType T) {
  if (T->isIntegerType() || stdSpecialization(T, "vector"))
    return true;
  const auto *D = T->getAsCXXRecordDecl();
  if (!D || !D->hasDefinition() || D->isUnion() || !D->isAggregate() ||
      D->getNumBases() || D->hasUserDeclaredDestructor())
    return false;
  for (auto *F : D->fields())
    if (!F->getType()->isIntegerType() &&
        !stdSpecialization(F->getType(), "vector"))
      return false;
  return true;
}

void Checker::declare(const VarDecl *D) {
  QualType T = D->getType();
  if (!D->hasLocalStorage() || isa<DecompositionDecl>(D) ||
      D->hasAttr<CleanupAttr>() || (handle(T) && !supportedHandle(T))) {
    error(D->getLocation(), "unsupported storage");
    return;
  }
  if (T->isReferenceType() && handle(T)) {
    auto *Target = D->hasInit() ? slot(D->getInit()) : nullptr;
    if (!Target || !Slots.count(Target))
      error(D->getLocation(), "expected a single tracked handle slot");
    else
      Aliases[D] = Target;
    return;
  }
  Value V = eval(D->getInit());
  if (T->isReferenceType() || handle(T)) {
    if (V.Sources.empty())
      error(D->getLocation(), "cannot establish borrow origin");
    // A declaration inside a loop or a contextual callee may execute again
    // with a different selection. Its AST identity is not a stable witness.
    if (T->isReferenceType() && V.Sources.size() > 1 && !LoopDepth &&
        Calls.empty() && !V.Selection)
      V.Selection = D;
    Slots[D] = V;
  } else if (!supportedObject(T))
    error(D->getLocation(), "unsupported local object type");
  expire(nullptr, D->getEndLoc());
}

static void join(State &Into, const State &Other) {
  for (auto &[D, V] : Into)
    if (auto I = Other.find(D); I != Other.end())
      V.merge(I->second);
}

// Structured control flow only. Return whether the statement can fall through.
// Unmodeled control transfers are errors, never silently dropped CFG edges.
bool Checker::statement(const Stmt *St) {
  if (!St || Failed || isa<NullStmt>(St))
    return true;
  if (auto *Block = dyn_cast<CompoundStmt>(St)) {
    bool FallsThrough = true;
    for (auto *Child : Block->body()) {
      FallsThrough = statement(Child);
      if (Failed || !FallsThrough)
        break;
    }
    for (auto *Child : Block->body())
      if (auto *DS = dyn_cast<DeclStmt>(Child))
        for (auto *D : DS->decls())
          if (auto *V = dyn_cast<VarDecl>(D)) {
            expire(V, Block->getRBracLoc());
            Slots.erase(V);
            Aliases.erase(V);
          }
    return FallsThrough;
  }
  if (auto *DS = dyn_cast<DeclStmt>(St)) {
    for (auto *D : DS->decls()) {
      if (auto *V = dyn_cast<VarDecl>(D))
        declare(V);
      else
        unsupported(DS);
    }
    return true;
  }
  if (auto *R = dyn_cast<ReturnStmt>(St)) {
    Value V = eval(R->getRetValue());
    QualType T = Function->getReturnType();
    if (!Calls.empty())
      unsupported(St);
    else if (handle(T) || T->isReferenceType()) {
      if (V.Sources.empty())
        error(R->getReturnLoc(), "cannot establish result origin");
      for (Place P : V.Sources)
        if (!P.external() || !covered(P, Spec.From))
          error(R->getReturnLoc(), "returned borrow is not covered by 'from'");
    }
    return false;
  }
  if (auto *If = dyn_cast<IfStmt>(St)) {
    if (If->getInit() || If->getConditionVariable() || If->isConsteval()) {
      unsupported(St);
      return false;
    }
    statement(If->getCond());
    State Entry = Slots;
    bool Then = statement(If->getThen());
    std::swap(Entry, Slots);
    bool Else = statement(If->getElse());
    if (!Else)
      Slots = std::move(Entry);
    else if (Then)
      join(Slots, Entry);
    return Then || Else;
  }
  if (isa<WhileStmt, ForStmt>(St)) {
    const Expr *Cond, *Inc = nullptr;
    const Stmt *Body;
    if (auto *W = dyn_cast<WhileStmt>(St)) {
      if (W->getConditionVariable())
        unsupported(St);
      Cond = W->getCond();
      Body = W->getBody();
    } else {
      auto *F = cast<ForStmt>(St);
      if (F->getInit() || F->getConditionVariable())
        unsupported(St);
      Cond = F->getCond();
      Body = F->getBody();
      Inc = F->getInc();
    }
    ++LoopDepth;
    llvm::scope_exit Exit([&] { --LoopDepth; });
    for (unsigned N = 0; N != 64 && !Failed; ++N) {
      State Header = Slots;
      statement(Cond);
      State After = Slots;
      if (!statement(Body)) {
        Slots = std::move(After);
        return true;
      }
      statement(Inc);
      State Next = Header;
      join(Next, Slots);
      if (Next == Header) {
        Slots = std::move(After);
        return true;
      }
      Slots = std::move(Next);
    }
    error(St->getBeginLoc(), "loop analysis did not converge");
    return false;
  }
  if (auto *E = dyn_cast<Expr>(St)) {
    eval(E);
    expire(nullptr, E->getEndLoc());
    return true;
  }
  unsupported(St);
  return false;
}

} // namespace

void Sema::CheckPlaceSetFunctions() {
  Contracts Specs;
  for (const auto *F : PlaceSetFunctions) {
    if (F->isInvalidDecl())
      continue;
    auto *A = F->getAttr<LifetimeCheckedAttr>();
    Contract C;
    if (F->getPreviousDecl() || F != F->getMostRecentDecl() ||
        F->isVariadic() ||
        (isa<CXXMethodDecl>(F) &&
         cast<CXXMethodDecl>(F)->isImplicitObjectMemberFunction())) {
      Diag(A->getLocation(), diag::err_place_set)
          << "expected a single non-variadic declaration with no implicit "
             "object parameter";
      continue;
    }
    if (!C.parse(F, A->getContract())) {
      Diag(A->getLocation(), diag::err_place_set)
          << "invalid lifetime contract";
      continue;
    }
    if (C.Trusted == F->doesThisDeclarationHaveABody()) {
      Diag(A->getLocation(), diag::err_place_set)
          << (C.Trusted ? "trusted primitive must be declaration-only"
                        : "checked function requires a definition");
      continue;
    }
    if (!C.Contextual) {
      auto T = F->getReturnType();
      bool Borrow = T->isReferenceType() || handle(T);
      if (llvm::any_of(F->parameters(), [](const ParmVarDecl *P) {
            QualType T = P->getType();
            return handle(T) ? !supportedHandle(T)
                             : !T->isReferenceType() && !T->isIntegerType();
          })) {
        Diag(A->getLocation(), diag::err_place_set)
            << "unsupported parameter type";
        continue;
      }
      if (F->isDependentContext() || (handle(T) && !supportedHandle(T)) ||
          (!T->isVoidType() && !T->isIntegerType() && !Borrow) ||
          (T->isReferenceType() && !T.getNonReferenceType()->isIntegerType()) ||
          Borrow != !C.From.empty()) {
        Diag(A->getLocation(), diag::err_place_set)
            << "unsupported result type or missing/misplaced 'from'";
        continue;
      }
    }
    Specs.try_emplace(F, std::move(C));
  }
  for (auto *F : PlaceSetFunctions) {
    auto I = Specs.find(F);
    if (I != Specs.end() && !I->second.Trusted && !I->second.Contextual)
      Checker(*this, Specs, F, I->second).run();
  }
  PlaceSetFunctions.clear();
}
