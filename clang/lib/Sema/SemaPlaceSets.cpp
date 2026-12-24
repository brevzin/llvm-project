//===- SemaPlaceSets.cpp - Experimental lifetime dependencies -------------===//
// Copyright Jump Trading LLC
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

#include "SemaPlaceSets.h"
#include "clang/AST/Attr.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/StmtCXX.h"
#include "clang/Sema/EnterExpressionEvaluationContext.h"
#include "clang/Sema/Initialization.h"
#include "clang/Sema/Lookup.h"
#include "clang/Sema/Overload.h"
#include "clang/Sema/Sema.h"
#include "clang/Sema/SemaDiagnostic.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/Support/SaveAndRestore.h"
#include "llvm/Support/raw_ostream.h"
#include <map>
#include <vector>

using namespace clang;

namespace {
const CXXRecordDecl *record(QualType T) {
  auto *D = T.getNonReferenceType()->getAsCXXRecordDecl();
  return D ? D->getDefinition() : nullptr;
}

// A class template can restrict its model to particular specializations. Use
// the substituted condition, never the presence of an attribute on the pattern.
bool enabled(const Decl *D, const Expr *Condition) {
  if (!Condition)
    return true;
  if (Condition->isValueDependent())
    return false;
  auto Value = Condition->getIntegerConstantExpr(D->getASTContext());
  return Value && !Value->isZero();
}

// Dependency names are local to a type. Zero denotes the whole value;
// explicit projections use one-based ordinals within that declaration.
ArrayRef<const IdentifierInfo *> dependencies(QualType T) {
  if (auto *D = record(T))
    if (auto *A = D->getAttr<LifetimeDependsOnAttr>())
      return {A->places_begin(), A->places_size()};
  return {};
}

bool handle(QualType T) {
  if (T.getNonReferenceType()->isPointerType())
    return true;
  const auto *D = record(T);
  const auto *A = D ? D->getAttr<LifetimeHandleAttr>() : nullptr;
  return D && D->hasTrivialDestructor() &&
         (A ? enabled(D, A->getCondition())
            : D->hasAttr<LifetimeDependsOnAttr>());
}

bool supportedHandle(QualType T) {
  T = T.getNonReferenceType();
  return T->isPointerType() ? T->getPointeeType()->isArithmeticType()
                            : handle(T);
}

// Copying one of these elements preserves the carried loan without running
// user code. Its location in an owner is a separate, shorter-lived loan.
bool storedHandle(QualType T) {
  auto *D = record(T);
  return D && handle(T) && D->isTriviallyCopyable() &&
         dependencies(T).size() <= 1;
}

bool handleAdapter(const FunctionDecl *F) {
  QualType Result = F->getReturnType();
  if (!Result->isReferenceType() || !storedHandle(Result) ||
      F->getNumParams() != 1)
    return false;
  QualType Param = F->getParamDecl(0)->getType();
  return Param->isReferenceType() &&
         F->getASTContext().hasSameUnqualifiedType(Result.getNonReferenceType(),
                                                   Param.getNonReferenceType());
}

bool region(QualType T);

// A verified single-loan representation has exactly one pointer field. Do not
// guess which pointer an origin denotes for a more complicated representation.
const FieldDecl *handleField(const CXXRecordDecl *D) {
  if (!D || D->isUnion() || !D->hasAttr<LifetimeHandleAttr>() ||
      llvm::any_of(D->bases(), [](const CXXBaseSpecifier &Base) {
        auto *B = record(Base.getType());
        return !B || !B->isEmpty();
      }))
    return nullptr;
  const FieldDecl *Result = nullptr;
  for (auto *F : D->fields()) {
    QualType T = F->getType();
    if (T->isIntegerType())
      continue;
    if (Result || !T->isPointerType() ||
        (!supportedHandle(T) && !region(T->getPointeeType())))
      return nullptr;
    Result = F;
  }
  return Result;
}

// Like attribute names, a region may be spelled __name__ in a header.
// Normalize at both declaration and use so they produce identical kill keys.
StringRef regionName(StringRef Name) {
  if (Name.size() > 4 && Name.starts_with("__") && Name.ends_with("__"))
    return Name.drop_front(2).drop_back(2);
  return Name;
}

unsigned dependency(QualType T, StringRef Name) {
  auto Names = dependencies(T);
  for (unsigned I = 0; I != Names.size(); ++I)
    if (regionName(Names[I]->getName()) == regionName(Name))
      return I + 1;
  return 0;
}

unsigned sequencePart(QualType T) {
  if (auto *D = record(T))
    if (auto *A = D->getAttr<LifetimeSequenceAttr>())
      return dependency(T, A->getPlace()->getName());
  return dependencies(T).size() == 1 ? 1 : 0;
}

// A region alias is a path through the representation, not another owner.
// Internally use declarations, so a public name and the corresponding private
// field access produce exactly the same path, including across nested owners.
using Projection =
    llvm::PointerUnion<const FieldDecl *, const LifetimeRegionAttr *,
                       const LifetimeOwnsAttr *>;
using RegionPath = SmallVector<Projection, 2>;
using RegionPack = SmallVector<const LifetimeOwnsAttr *, 2>;

RegionPack lookupPack(const CXXRecordDecl *D, StringRef Name) {
  RegionPack Pack;
  for (auto *A : D->specific_attrs<LifetimeOwnsAttr>()) {
    if (regionName(A->getRegion()->getName()) != Name)
      continue;
    if (A->getPackIndex() != static_cast<int>(Pack.size()) ||
        !A->getElement()->isObjectType())
      return {};
    Pack.push_back(A);
  }
  return Pack;
}

const LifetimeOwnsAttr *typedRegion(const RegionPath &Path) {
  return Path.empty() ? nullptr
                      : dyn_cast<const LifetimeOwnsAttr *>(Path.back());
}

RegionPath lookupRegion(const CXXRecordDecl *D, StringRef Name,
                        unsigned Depth = 0) {
  if (!D || D->hasAttr<LifetimeHandleAttr>() ||
      D->hasAttr<LifetimeDependsOnAttr>() || Depth >= 32)
    return {};
  RegionPath Result;
  for (auto *F : D->fields())
    if (F->getName() == Name)
      return {};
  for (auto *A : D->specific_attrs<LifetimeRegionAttr>()) {
    if (regionName(A->getRegion()->getName()) != Name ||
        !enabled(D, A->getCondition()))
      continue;
    if (!Result.empty())
      return {};
    Result.push_back(A);
  }
  for (auto *A : D->specific_attrs<LifetimeOwnsAttr>()) {
    if (regionName(A->getRegion()->getName()) != Name)
      continue;
    if (!Result.empty() || A->getPackIndex() >= 0 ||
        !A->getElement()->isObjectType())
      return {};
    Result.push_back(A);
  }
  for (auto *A : D->specific_attrs<LifetimeRegionAliasAttr>()) {
    if (regionName(A->getRegion()->getName()) != Name)
      continue;
    if (!Result.empty())
      return {};
    for (auto *F : D->fields()) {
      if (F->getIdentifier() != A->getMember() ||
          F->getType()->isReferenceType())
        continue;
      Result = lookupRegion(record(F->getType()),
                            regionName(A->getTarget()->getName()), Depth + 1);
      if (!Result.empty())
        Result.insert(Result.begin(), F);
      break;
    }
  }
  return Result;
}

bool region(QualType T) {
  auto *D = record(T);
  if (!D || D->hasAttr<LifetimeHandleAttr>() ||
      D->hasAttr<LifetimeDependsOnAttr>())
    return false;
  if (D->hasAttr<LifetimeOwnsAttr>() || D->hasAttr<LifetimeRegionAliasAttr>())
    return true;
  for (auto *A : D->specific_attrs<LifetimeRegionAttr>())
    if (enabled(D, A->getCondition()))
      return true;
  return false;
}

// These constructors can have effects, but no borrow can escape through the
// newly constructed object. Other representations need a storage contract.
bool scalarRecord(QualType T) {
  auto *D = record(T);
  return D && !D->isUnion() && !D->getNumBases() && !D->isLambda() &&
         !D->isPolymorphic() && !region(T) &&
         !D->hasAttr<LifetimeHandleAttr>() &&
         !D->hasAttr<LifetimeDependsOnAttr>() &&
         llvm::all_of(D->fields(), [](const FieldDecl *F) {
           return F->getType()->isArithmeticType();
         });
}

const LifetimeOwnsAttr *singleRegion(const CXXRecordDecl *D) {
  const LifetimeOwnsAttr *Only = nullptr;
  for (auto *A : D->specific_attrs<LifetimeOwnsAttr>()) {
    if (Only)
      return nullptr;
    Only = A;
  }
  return Only;
}

const LifetimeOwnsAttr *scalarStorage(QualType T) {
  auto *D = record(T);
  auto *A = D ? singleRegion(D) : nullptr;
  if (!A || !A->getLayout() || A->getPackIndex() >= 0 ||
      !A->getElement()->isArithmeticType())
    return nullptr;
  return A;
}

const LifetimeCheckedAttr *invariant(const CXXRecordDecl *D) {
  auto *A = D ? D->getAttr<LifetimeCheckedAttr>() : nullptr;
  return A && !A->getContract().empty() ? A : nullptr;
}

// A product has distinct storage for each field, including fields with the
// same type. Require a unique region per field for content-slot lookup.
using Regions = SmallVector<RegionPath, 2>;
Regions productRegions(QualType T) {
  auto *D = record(T);
  if (!D || (!D->isAggregate() && !invariant(D)) || D->isUnion() ||
      D->getNumBases() || region(T) || handle(T))
    return {};
  Regions Paths;
  bool HasCollection = false;
  for (auto *Field : D->fields()) {
    auto *Owner = record(Field->getType());
    if (!Owner || Field->getType()->isReferenceType())
      return {};
    auto *A = singleRegion(Owner);
    if (!A)
      return {};
    Paths.push_back({Field, A});
    HasCollection |= storedHandle(A->getElement());
  }
  if (!HasCollection)
    return {};
  return Paths;
}

// The first invariant relates one descriptor collection to the single
// region of its sibling. Use the same paths for symbolic receivers and
// concrete calls, regardless of declaration order.
struct Invariant {
  RegionPath Target, Source;
};
std::optional<Invariant> resolveInvariant(QualType T) {
  const auto *A = invariant(record(T));
  if (!A)
    return std::nullopt;
  auto Paths = productRegions(T);
  if (Paths.size() != 2)
    return std::nullopt;
  if (!storedHandle(typedRegion(Paths[0])->getElement()))
    std::swap(Paths[0], Paths[1]);
  if (!typedRegion(Paths[1])->getElement()->isArithmeticType())
    return std::nullopt;
  SmallVector<StringRef, 10> Tokens;
  A->getContract().split(Tokens, ' ', -1, false);
  auto matches = [&](unsigned I, const RegionPath &R) {
    auto *Field = cast<const FieldDecl *>(R.front());
    return Field->getIdentifier() && Tokens[I] == Field->getName() &&
           Tokens[I + 1] == "." &&
           regionName(Tokens[I + 2]) ==
               regionName(typedRegion(R)->getRegion()->getName());
  };
  if (Tokens.size() != 10 || Tokens[0] != "stores" || Tokens[1] != "(" ||
      Tokens[5] != "," || Tokens[9] != ")" || !matches(2, Paths[0]) ||
      !matches(6, Paths[1]))
    return std::nullopt;
  return Invariant{Paths[0], Paths[1]};
}

bool supportedElement(QualType T) {
  return T->isArithmeticType() || region(T) || scalarRecord(T);
}

// A record can be referred to when every borrow it might contain is confined
// to the region of a field. This says nothing about constructing or copying
// it, which might run code that the checker hasn't seen.
bool supportedReferent(QualType T) {
  if (supportedElement(T))
    return true;
  auto *D = record(T);
  return D && !D->isUnion() && !D->getNumBases() && !D->isLambda() &&
         !D->isPolymorphic() && !handle(T) &&
         llvm::all_of(D->fields(), [](const FieldDecl *F) {
           return !F->getType()->isReferenceType() &&
                  supportedElement(F->getType());
         });
}

// An overloaded operator-> lends a pointer to an element. Its referent can be
// used at once, like that of operator*. This does not make such a pointer a
// supported variable, parameter or stored handle.
bool elementPointer(QualType T) {
  return T->isPointerType() && supportedReferent(T->getPointeeType());
}

// Stateless customization-point objects, default projections and empty
// results can participate in checked calls without carrying a loan.
bool stateless(QualType T) {
  auto *D = record(T);
  return D && D->isEmpty() && D->isTriviallyCopyable() &&
         D->hasTrivialDestructor() && !D->isLambda() && !handle(T) &&
         !region(T);
}

// Instantiation of an out-of-line definition may replace parameter names and
// omit a non-inherited attribute on the in-class declaration. Find the source
// of the contract on the pattern, not on a synthesized specialization.
const FunctionDecl *contractSource(const FunctionDecl *F) {
  if (auto *Pattern = F->getTemplateInstantiationPattern())
    F = Pattern;
  const FunctionDecl *Source = nullptr;
  for (const auto *D : F->redecls()) {
    if (!D->hasAttr<LifetimeCheckedAttr>())
      continue;
    if (Source)
      return nullptr;
    Source = D;
  }
  return Source;
}

// Availability belongs to an operation, not to the existence of storage.
bool available(const FunctionDecl *F) {
  // Instantiating an out-of-line definition can drop declaration attributes.
  // A lost condition must not make the contract universally applicable.
  if (!F->hasAttr<LifetimeWhenAttr>()) {
    const auto *Source = contractSource(F);
    return !Source || !Source->hasAttr<LifetimeWhenAttr>();
  }
  for (auto *A : F->specific_attrs<LifetimeWhenAttr>())
    if (!enabled(F, A->getCondition()))
      return false;
  return true;
}

bool hasEmptyTrustedContract(const FunctionDecl *F) {
  const auto *Source = contractSource(F);
  return Source &&
         Source->getAttr<LifetimeCheckedAttr>()->getContract().trim() ==
             "trusted";
}

// Primitive constructors produce a value. A checked invariant constructor
// instead initializes its fields at a symbolic destination (argument zero).
bool hasReceiver(const FunctionDecl *F) {
  auto *M = dyn_cast<CXXMethodDecl>(F);
  return M && M->isImplicitObjectMemberFunction() &&
         (!isa<CXXConstructorDecl>(M) || invariant(M->getParent()));
}

QualType inputType(const FunctionDecl *F, unsigned Param) {
  if (hasReceiver(F) && !Param)
    return cast<CXXMethodDecl>(F)->getFunctionObjectParameterType();
  return F->getParamDecl(Param - hasReceiver(F))->getType();
}

// A product such as pair<iterator, bool> carries the dependencies of its only
// handle. The other fields are scalars, so there is nothing else to name.
const FieldDecl *carriedHandle(QualType T) {
  auto *D = T->isReferenceType() ? nullptr : record(T);
  if (!D || D->isUnion() || D->getNumBases() || D->isLambda() || handle(T) ||
      region(T) || !D->hasTrivialDestructor())
    return nullptr;
  const FieldDecl *Result = nullptr;
  for (auto *F : D->fields()) {
    if (F->getType()->isArithmeticType())
      continue;
    if (Result || F->getType()->isReferenceType() ||
        !supportedHandle(F->getType()))
      return nullptr;
    Result = F;
  }
  return Result;
}

QualType outputType(const FunctionDecl *F) {
  if (auto *Ctor = dyn_cast<CXXConstructorDecl>(F))
    return Ctor->getFunctionObjectParameterType();
  if (auto *Field = carriedHandle(F->getReturnType()))
    return Field->getType();
  return F->getReturnType();
}

// The attribute parser preserved token boundaries. Resolve roots to parameter
// numbers, not caller spellings. No C++ lookup or evaluation in a contract.
struct Path {
  static constexpr unsigned Result = ~0u;
  unsigned Param;
  bool Origin = false;
  RegionPath Projections;
  bool Destroys = false;
  // A terminal .any names a subtree, even if its root type is incomplete.
  QualType Any;
  // A wildcard already bound inside a visible definition must not be
  // narrowed again when the result crosses another call boundary.
  bool BoundAny = false;
  const StringLiteral *Literal = nullptr;
  unsigned Part = 0;
  unsigned ResultPart = 0;
  bool Object = false;

  bool operator==(const Path &P) const {
    return Param == P.Param && Origin == P.Origin &&
           Projections == P.Projections && Destroys == P.Destroys &&
           Any == P.Any && BoundAny == P.BoundAny && Literal == P.Literal &&
           Part == P.Part && ResultPart == P.ResultPart && Object == P.Object;
  }
};

// For a visible specialization, append the closure's reference captures to
// its formal inputs. The *places* filling those inputs vary from call to call.
// A selected descriptor's payload is an implicit input, not storage owned
// A symbolic read of stored handles from an incoming collection. All denotes a
// whole-container copy snapshot (which may be empty).
struct StoredRead {
  Path Collection;
  bool All = false;
};

struct Inference {
  const ParmVarDecl *Callable = nullptr;
  const ParmVarDecl *OwnerParameter = nullptr;
  SmallVector<const VarDecl *, 2> Captures;
  enum { Pending, Computing, Complete, Invalid } Status = Pending;
  bool OnDemand = false;
  bool ReturnsCallable = false;
  const LambdaExpr *ReturnedProjection = nullptr;
  Regions ResultRegions;
  SmallVector<std::pair<Path, Path>, 0> Invariants;
  SmallVector<StoredRead, 0> Reads;
  SmallVector<Path, 0> Anchors;
  struct Requirement {
    Path Kill, Use;
    SourceLocation Where;
    bool Callback;
  };
  SmallVector<Requirement, 2> Requires;
  struct Flow {
    Path Before;
    SmallVector<Path, 2> After;
    bool MayDie = false;
  };
  SmallVector<Flow, 0> Flows;
};

// Capturing a handle slot by reference requires tracking possible writebacks,
// not just taking a snapshot of its current target. Leave that to contextual.
const VarDecl *captureRoot(const LambdaCapture &Capture) {
  if (Capture.getCaptureKind() != LCK_ByRef || !Capture.capturesVariable())
    return nullptr;
  auto *V = dyn_cast<VarDecl>(Capture.getCapturedVar());
  if (!V || V->isInitCapture() || !V->hasLocalStorage())
    return nullptr;
  QualType T = V->getType().getNonReferenceType();
  return T->isArithmeticType() || region(T) ? V : nullptr;
}

// A checked forwarder stores the selected specialization and a permutation
// (possibly with repetitions) of its inputs, not a second copy of its effects.
struct ProjectedCall {
  const FunctionDecl *Target;
  SmallVector<unsigned, 4> Inputs;
  bool ReturnsSelf = false;
};

// Each possible outcome can retire old storage before delegating one
// operation. Requirements and result origins are common to all outcomes.
struct Effects {
  struct Store {
    Path Target;
    SmallVector<Path, 2> Sources;
  };
  SmallVector<Store, 0> Stores;
  SmallVector<Path, 2> Kills;
  // Construct or assign an element of the receiver, or a field of one, from
  // the listed inputs.
  struct Operation {
    RegionPath Where;
    QualType Type;
    SmallVector<unsigned, 4> Args;
  };
  std::optional<Operation> Construct, Assign;
  struct Transfer {
    Path Source, Target;
    bool Exchange;
  };
  std::optional<Transfer> Storage;
};

struct Contract : Effects {
  SmallVector<Path, 2> From;
  SmallVector<Path, 2> Uses;

  bool needs(unsigned Param, unsigned Part) const {
    bool Restricted = false;
    for (const auto &P : Uses) {
      if (P.Param != Param)
        continue;
      if (P.Part == Part)
        return true;
      Restricted = true;
    }
    return !Restricted;
  }
  SmallVector<Effects, 0> Outcomes;
  std::optional<ProjectedCall> Project;
  const LambdaExpr *Factory = nullptr;
  std::optional<Inference> Infer;
  SmallVector<std::pair<Path, Path>, 1> Separate, Same;
  bool Trusted = false;
  struct Choice {
    unsigned Callable;
    Path Base;
    RegionPack Regions;
  };
  std::optional<Choice> InvokeOne;
  struct Write {
    unsigned Output, Input;
  };
  std::optional<Write> Writes;
  const LifetimeOwnsAttr *InitiallyEmpty = nullptr;
  struct Copy {
    const LifetimeOwnsAttr *Region;
    unsigned Param;
    enum { Elements, List, Range } From;
  };
  std::optional<Copy> Copies;
  std::optional<unsigned> BoundPart;
  enum Adapter { None, Observe, Map, Yield, Partial, Compose } Adapt = None;
  unsigned Callable = 0;
  QualType ProjectionArgument;
  SmallVector<Path, 1> Clears;
  const LifetimeOwnsAttr *Relocated = nullptr;
  TypeAliasTemplateDecl *RelocationSource = nullptr;
  bool Contextual = false;
  bool External = false;
  std::optional<std::pair<Path, Path>> Rebind, Invoke;

  // Only deduce a closure result when the entire body is its construction
  // from incoming references. Never let a reference to a local escape.
  bool closureFactory(const FunctionDecl *F) {
    auto *Body = dyn_cast_or_null<CompoundStmt>(F->getBody());
    if (!Body || Body->size() != 1 || isa<CXXMethodDecl>(F))
      return false;
    auto *R = dyn_cast<ReturnStmt>(Body->body_front());
    auto *L = R ? dyn_cast_or_null<LambdaExpr>(R->getRetValue()) : nullptr;
    if (!L || F->getReturnType()->isReferenceType() ||
        llvm::any_of(F->parameters(), [](const ParmVarDecl *P) {
          return !P->getType()->isReferenceType();
        }))
      return false;
    for (auto &C : L->captures()) {
      auto *P = dyn_cast_or_null<ParmVarDecl>(captureRoot(C));
      if (!P || P->getDeclContext() != F)
        return false;
    }
    Factory = L;
    return true;
  }

  bool deduce(const FunctionDecl *F) {
    // Destruction is checked against the local-cleanup protocol, and a
    // handle constructor has to establish its declared representation.
    if (isa<CXXDestructorDecl>(F) ||
        (isa<CXXConstructorDecl>(F) && handle(outputType(F)) &&
         dependencies(outputType(F)).empty()))
      return false;
    for (auto *P : F->parameters()) {
      QualType T = P->getType();
      auto *D = record(T);
      // A value parameter owns a distinct object but can receive storage
      // with live caller loans. Exclude other potential aliases for now.
      if (!T->isReferenceType() && region(T)) {
        if (isa<CXXMethodDecl>(F) || F->isOverloadedOperator() ||
            !scalarStorage(T) ||
            llvm::any_of(F->parameters(), [P](const ParmVarDecl *Other) {
              return Other != P && !Other->getType()->isArithmeticType();
            }))
          return false;
        Infer.emplace();
        Infer->OwnerParameter = P;
        continue;
      }
      if (!D || !D->isLambda())
        continue;
      if ((hasReceiver(F) &&
           !stateless(
               cast<CXXMethodDecl>(F)->getFunctionObjectParameterType())) ||
          !F->isTemplateInstantiation() || Infer || !D->isTriviallyCopyable() ||
          !D->hasTrivialDestructor())
        return false;
      // Validate the selected operator() at the invocation, after substitution
      // of a generic lambda's parameter and return types.
      Infer.emplace();
      Infer->Callable = P;
      Infer->ReturnsCallable = !F->getReturnType()->isReferenceType() &&
                               record(F->getReturnType()) == D;
      for (auto &Capture : D->captures()) {
        auto *V = captureRoot(Capture);
        if (!V)
          return false;
        Infer->Captures.push_back(V);
      }
    }
    if (!Infer)
      Infer.emplace();
    // The return expression must prove how each result region gets there.
    QualType R = F->getReturnType();
    if (!hasReceiver(F) && !R->isReferenceType() && R->isRecordType()) {
      if (region(R)) {
        auto *A = singleRegion(record(R));
        if (A && A->getLayout() && A->getPackIndex() < 0)
          Infer->ResultRegions.push_back({A});
      } else {
        Infer->ResultRegions = productRegions(R);
      }
    }
    return true;
  }

  // A reference to the slot (prefix increment) and a borrow of its target
  // (dereference) must never be interchangeable.
  bool namesHandleSlot(const FunctionDecl *F) const {
    return hasReceiver(F) &&
           handle(cast<CXXMethodDecl>(F)->getFunctionObjectParameterType()) &&
           llvm::any_of(From, [](const Path &P) {
             return P.Param == 0 && !P.Origin && !P.Object && P.Any.isNull();
           });
  }
  bool returnsSelf(const FunctionDecl *F) const {
    QualType T = F->getReturnType();
    return namesHandleSlot(F) && From.size() == 1 &&
           T->isLValueReferenceType() &&
           F->getASTContext().hasSameUnqualifiedType(
               T.getNonReferenceType(),
               cast<CXXMethodDecl>(F)->getFunctionObjectParameterType());
  }

  // Keep the interface independent of which record definitions happen to be
  // visible in this TU. In particular a forward-declared record is not an
  // empty set of sources. Only refine a wildcard when using a call result.
  void defaultResult(const FunctionDecl *F) {
    QualType R = F->getReturnType();
    if (!From.empty() || dependencies(R).size() > 1 ||
        (!R->isReferenceType() && !handle(R)))
      return;
    ASTContext &Ctx = F->getASTContext();
    auto target = [](QualType T) {
      T = T.getNonReferenceType();
      return T->isPointerType() ? T->getPointeeType() : T;
    };
    QualType Out = target(R);
    auto add = [&](unsigned Index, QualType T) {
      QualType Object = T.getNonReferenceType();
      if (dependencies(T).size() > 1)
        return;
      if (T->isReferenceType() && Object->isRecordType()) {
        Path P{Index};
        P.Any = Object;
        From.push_back(P);
      } else if (Object->isPointerType() || Object->isRecordType()) {
        // Supported by-value records are single-loan handles.
        if (Ctx.hasSameUnqualifiedType(target(T), Out) ||
            (Object->isRecordType() && Out->isArithmeticType()))
          From.push_back({Index, true});
      } else if (T->isReferenceType() &&
                 Ctx.hasSameUnqualifiedType(Object, Out))
        From.push_back({Index});
    };
    unsigned Index = 0;
    if (hasReceiver(F))
      add(Index++,
          cast<CXXMethodDecl>(F)->getFunctionObjectParameterReferenceType());
    for (auto *P : F->parameters())
      add(Index++, P->getType());
  }

  // Accept a decimal index or the name of an integral template argument.
  static std::optional<uint64_t> packIndex(const FunctionDecl *F,
                                           StringRef Name) {
    uint64_t Index;
    if (!Name.getAsInteger(10, Index))
      return Index;
    auto *Template = F->getPrimaryTemplate();
    auto *Args = F->getTemplateSpecializationArgs();
    if (Template && Args) {
      auto *Params = Template->getTemplateParameters();
      for (unsigned I = 0; I < Params->size() && I < Args->size(); ++I) {
        const auto &Arg = (*Args)[I];
        if (Params->getParam(I)->getName() == Name &&
            Arg.getKind() == TemplateArgument::Integral)
          return Arg.getAsIntegral().getLimitedValue();
      }
    }
    return std::nullopt;
  }

  bool parse(const FunctionDecl *F, const FunctionDecl *Source) {
    // A forwarding pack binds as a unit, never as a single parameter at
    // the spelling's index. The parameters before it, or all parameters of
    // any other contract, require a one-to-one mapping.
    unsigned Fixed = Source->getNumParams();
    bool ForwardPack =
        Fixed && Source->getParamDecl(Fixed - 1)->isParameterPack();
    Fixed -= ForwardPack;
    if (ForwardPack ? F->getNumParams() < Fixed : F->getNumParams() != Fixed)
      return false;
    StringRef Text = Source->getAttr<LifetimeCheckedAttr>()->getContract();
    auto word = [&]() { return Text.split(' ').first; };
    auto take = [&](StringRef S) {
      if (word() != S || Text.empty())
        return false;
      Text = Text.split(' ').second;
      return true;
    };
    const unsigned Offset = hasReceiver(F);
    enum PathUse { Ordinary, CallbackSlot, Construction };
    auto path = [&](Path &P, PathUse Use = Ordinary,
                    RegionPack *Expansion = nullptr) {
      P.Origin = Text.consume_front("origin ( ");
      QualType T;
      if ((Offset || (Use == Construction && isa<CXXConstructorDecl>(F))) &&
          take("this")) {
        P.Param = 0;
        T = cast<CXXMethodDecl>(F)->getFunctionObjectParameterType();
      } else {
        for (unsigned I = 0; I != Fixed; ++I) {
          const auto *V = Source->getParamDecl(I);
          if (V->getIdentifier() && take(V->getName())) {
            P.Param = I + Offset;
            T = F->getParamDecl(I)->getType();
            break;
          }
        }
        if (T.isNull())
          return false;
      }
      if (Use == CallbackSlot) {
        auto *D = record(T);
        return !P.Origin && !T->isReferenceType() && D && D->isLambda();
      }
      if (P.Origin)
        return handle(T) && dependencies(T).size() <= 1 && take(")");
      if (handle(T) && Text.starts_with(". ") && !Text.starts_with(". any ")) {
        take(".");
        P.Origin = true;
        P.Part = dependency(T, word());
        return P.Part && take(word());
      }
      while (take(".")) {
        if (take("any")) {
          if (dependencies(T).size() > 1)
            return false;
          P.Any = T.getNonReferenceType();
          return true;
        }
        const auto *D = record(T);
        if (!D || D->isUnion() || handle(T))
          return false;
        StringRef Name = word();
        if (!take(Name))
          return false;
        auto Fields = D->fields();
        auto I = llvm::find_if(Fields, [&](const FieldDecl *Field) {
          return Field->getIdentifier() && Field->getName() == Name;
        });
        if (I != Fields.end()) {
          // A stored pointer's target is not a subobject of its container.
          T = (*I)->getType();
          if ((*I)->isBitField() || T->isReferenceType() || handle(T))
            return false;
          P.Projections.push_back(*I);
        } else {
          if (Expansion && take("...")) {
            *Expansion = lookupPack(D, regionName(Name));
            return !Expansion->empty();
          }
          RegionPath R;
          if (take("[")) {
            auto Pack = lookupPack(D, regionName(Name));
            auto Index = packIndex(F, word());
            if (!Index || *Index >= Pack.size() || !take(word()) || !take("]"))
              return false;
            R.push_back(Pack[*Index]);
          } else {
            R = lookupRegion(D, regionName(Name));
            if (R.empty())
              return false;
          }
          P.Projections.append(R.begin(), R.end());
          if (word() != ".")
            return true;
          auto *A = typedRegion(R);
          if (!A)
            return false;
          T = A->getElement();
        }
      }
      if (!P.Projections.empty())
        return true;
      if (auto *D = record(T); D && D->hasAttr<LifetimeHandleAttr>())
        return handle(T);
      return P.Param < Offset || T->isReferenceType() || handle(T);
    };
    if (Text.empty())
      return !ForwardPack;
    Trusted = take("trusted");
    if (ForwardPack && !Trusted)
      return false;
    External = !Trusted && take("external");
    if (Trusted || External) {
      if (Text.empty())
        return true;
      if (!take(","))
        return false;
    } else if (take("contextual")) {
      Contextual = true;
      return Text.empty() && !isa<CXXConstructorDecl>(F) &&
             F->getReturnType()->isVoidType();
    }
    if (Trusted && take("copies")) {
      auto *M = dyn_cast<CXXMethodDecl>(F);
      auto *Ctor = dyn_cast<CXXConstructorDecl>(F);
      Path Dst;
      if (!M || ForwardPack || !take("(") || word() != "this" ||
          !path(Dst, Construction) || Dst.Projections.size() != 1 ||
          !Dst.Any.isNull() || !take(","))
        return false;
      if (!Ctor && (!Offset || M->getOverloadedOperator() != OO_Equal ||
                    !M->getReturnType()->isLValueReferenceType() ||
                    !F->getASTContext().hasSameUnqualifiedType(
                        M->getReturnType().getNonReferenceType(),
                        M->getFunctionObjectParameterType())))
        return false;
      auto *A = typedRegion(Dst.Projections);
      if (!A)
        return false;
      if (Text.split(' ').second.starts_with(". ")) {
        Path Src;
        if (F->getNumParams() != 1 ||
            !(Ctor ? Ctor->isCopyConstructor()
                   : M->isCopyAssignmentOperator()) ||
            !path(Src) || Src.Param != Offset || Src.Projections.size() != 1 ||
            typedRegion(Src.Projections) != A || !Src.Any.isNull())
          return false;
        Copies = Copy{A, Offset, Copy::Elements};
      } else {
        unsigned I = 0;
        while (I != F->getNumParams() &&
               !take(Source->getParamDecl(I)->getName()))
          ++I;
        if (I == F->getNumParams())
          return false;
        QualType T = F->getParamDecl(I)->getType();
        bool Range = T->isReferenceType() || handle(T);
        if (Range ? !Ctor : F->getNumParams() != 1)
          return false;
        Copies = Copy{A, I + Offset, Range ? Copy::Range : Copy::List};
      }
      if (!take(")"))
        return false;
      if (!Ctor) {
        if (!take(",") || !take("returns_from") || !take("(") || !take("this") ||
            !take(")"))
          return false;
        From.push_back({0});
      }
      return Text.empty();
    }
    auto binding = [&] {
      Path P;
      if (!Offset || !take("(") || word() != "this" || !path(P) ||
          !P.Any.isNull() || !P.Projections.empty() ||
          (!P.Part && dependencies(inputType(F, 0)).size() > 1))
        return false;
      BoundPart = P.Part;
      return true;
    };
    if (Trusted && take("bound") && (!binding() || !take(")") || !take(",")))
      return false;
    if (Trusted && take("partial")) {
      Adapt = Partial;
      return take("(") && take(")") && Offset && F->getNumParams() == 1 &&
             F->getParamDecl(0)->getType()->isReferenceType() && Text.empty();
    }
    if (Trusted && take("compose")) {
      Adapt = Compose;
      return take("(") && take(")") && !Offset && F->getNumParams() == 2 &&
             handle(F->getReturnType()) && Text.empty();
    }
    if (Trusted && take("yields")) {
      Adapt = Yield;
      if (F->getNumParams() || !binding())
        return false;
      if (take(",")) {
        auto *Name = &F->getASTContext().Idents.get(word());
        auto Found = cast<CXXMethodDecl>(F)->getParent()->lookup(Name);
        if (!Found.isSingleResult() || !take(word()))
          return false;
        auto *Alias = dyn_cast<TypeAliasDecl>(Found.front());
        if (!Alias)
          return false;
        ProjectionArgument = Alias->getUnderlyingType();
      }
      return take(")") && Text.empty();
    }
    if (Trusted && (word() == "observes" || word() == "maps")) {
      Adapt = take("observes") ? Observe : Map;
      if (Adapt == Map && !take("maps"))
        return false;
      Path Base, Fn;
      if (!take("(") || !path(Base) || !take(",") || !path(Fn) || !take(")") ||
          !Text.empty() || Base.Origin || !Base.Projections.empty() ||
          !Base.Any.isNull() || Base.Param < Offset || Fn.Param < Offset ||
          Base.Param == Fn.Param || !handle(F->getReturnType()))
        return false;
      // The result refers to an owner, but copies a handle. It would have to
      // become an owner itself in order to keep the elements of an rvalue.
      QualType T = inputType(F, Base.Param);
      if (handle(T))
        Base.Origin = true;
      else if (auto *A = region(T) ? singleRegion(record(T)) : nullptr;
               A && T->isLValueReferenceType())
        Base.Projections.push_back(A);
      else
        return false;
      Callable = Fn.Param;
      From.push_back(Base);
      return true;
    }
    if (Trusted && take("invokes_one")) {
      auto &C = InvokeOne.emplace();
      Path Callback;
      if (Offset || F->getNumParams() != 2 ||
          !F->getReturnType()->isVoidType() || !take("(") || !path(Callback) ||
          !Callback.Projections.empty() || Callback.Origin ||
          !Callback.Any.isNull() || !take(",") ||
          !path(C.Base, Ordinary, &C.Regions) || C.Regions.empty() ||
          !C.Base.Projections.empty() || Callback.Param == C.Base.Param ||
          !take(")") || !Text.empty())
        return false;
      C.Callable = Callback.Param;
      return F->getParamDecl(C.Base.Param)->getType()->isLValueReferenceType();
    }
    auto operation = [&](Effects &Arm, StringRef Op) {
      if (Arm.Storage)
        return false;
      if (Op == "transfers" || Op == "exchanges") {
        // A transfer occupies a whole outcome. For a constructor, `this`
        // names the object being initialized rather than a formal input.
        if (!Trusted || Arm.Construct || Arm.Assign || !Arm.Kills.empty() ||
            F->getNumParams() != 1 ||
            (!Offset && (!isa<CXXConstructorDecl>(F) || Op == "exchanges")))
          return false;
        auto &Move = Arm.Storage.emplace();
        Move.Exchange = Op == "exchanges";
        if (!path(Move.Source) || Move.Source.Param != Offset || !take(",") ||
            word() != "this" || !path(Move.Target, Construction) ||
            Move.Source.Projections.size() != 1 ||
            Move.Target.Projections.size() != 1 || !Move.Source.Any.isNull() ||
            !Move.Target.Any.isNull())
          return false;
        auto *Src = typedRegion(Move.Source.Projections);
        auto *Dst = typedRegion(Move.Target.Projections);
        QualType Arg = F->getParamDecl(0)->getType();
        if (!Src || !Dst || !Src->getLayout() || !Dst->getLayout() ||
            !Arg->isReferenceType() ||
            Arg.getNonReferenceType().isConstQualified() ||
            !F->getASTContext().hasSameType(Src->getElement(),
                                            Dst->getElement()))
          return false;
        Move.Source.Destroys = Move.Target.Destroys = true;
        return true;
      }
      if (Op == "constructs" || Op == "assigns") {
        Path P;
        if (!Trusted || Relocated || Arm.Construct || Arm.Assign ||
            (!Offset && !isa<CXXConstructorDecl>(F)) || word() != "this" ||
            !path(P, Construction) || P.Projections.empty() || !P.Any.isNull())
          return false;
        // Name a whole element, or a field of one.
        ArrayRef<Projection> Where = P.Projections;
        auto *Region = dyn_cast<const LifetimeOwnsAttr *>(Where.front());
        if (!Region || !llvm::all_of(Where.drop_front(), [](Projection X) {
              return isa<const FieldDecl *>(X);
            }))
          return false;
        Effects::Operation Do{P.Projections, Region->getElement(), {}};
        if (Where.size() > 1)
          Do.Type = cast<const FieldDecl *>(Where.back())->getType();
        // Bind each listed parameter, in order, and a pack as a unit. Reading
        // any other parameter must not run code that the contract hides.
        unsigned I = 0;
        for (auto *Param : Source->parameters()) {
          StringRef Rest = Text;
          bool Pack = Param->isParameterPack();
          bool Listed = Param->getIdentifier() && take(",") &&
                        take(Param->getName()) && (!Pack || take("..."));
          if (!Listed)
            Text = Rest;
          for (unsigned E = Pack ? F->getNumParams() : I + 1; I < E; ++I) {
            QualType T = F->getParamDecl(I)->getType();
            if (Listed ? !T->isReferenceType()
                       : !T.getNonReferenceType()->isArithmeticType())
              return false;
            if (Listed)
              Do.Args.push_back(I + Offset);
          }
        }
        if (!supportedElement(Do.Type) &&
            !(Op != "assigns" && &Arm == this && Offset && Where.size() == 1 &&
              Region->getLayout() && storedHandle(Do.Type)))
          return false;
        if (Op == "assigns") {
          if (!Offset || Do.Args.size() != 1 || !Arm.Kills.empty() ||
              Do.Type.isConstQualified())
            return false;
          Arm.Assign = std::move(Do);
        } else
          Arm.Construct = std::move(Do);
        return true;
      }
      if (Op != "invalidates" && Op != "destroys")
        return false;
      if (Arm.Construct || Arm.Assign)
        return false;
      do {
        Path P;
        RegionPack Pack;
        const LifetimeOwnsAttr *Excluded = nullptr;
        if (Text.consume_front("others ( ")) {
          if (!path(P) || !take(")") || P.Projections.size() != 1 ||
              !P.Any.isNull())
            return false;
          Excluded = typedRegion(P.Projections);
          if (!Excluded || Excluded->getPackIndex() < 0)
            return false;
          auto *Owner =
              P.Param < Offset
                  ? cast<CXXMethodDecl>(F)->getParent()
                  : record(F->getParamDecl(P.Param - Offset)->getType());
          Pack =
              lookupPack(Owner, regionName(Excluded->getRegion()->getName()));
          P.Projections.clear();
        } else if (!path(P, Ordinary, &Pack))
          return false;
        P.Destroys = Op == "destroys";
        if (!Pack.empty()) {
          for (auto *A : Pack) {
            if (A == Excluded)
              continue;
            Path K = P;
            K.Projections.push_back(A);
            Arm.Kills.push_back(K);
          }
          continue;
        }
        if (P.Projections.empty() || !P.Any.isNull() ||
            isa<const FieldDecl *>(P.Projections.back()) ||
            (P.Destroys && !typedRegion(P.Projections)))
          return false;
        Arm.Kills.push_back(P);
      } while (take(","));
      return true;
    };
    do {
      StringRef Op = word();
      if (!take(Op) || !take("("))
        return false;
      if (Op == "one_of") {
        if (!Trusted || !Offset || !Outcomes.empty())
          return false;
        bool Unchanged = false;
        do {
          if (!take("("))
            return false;
          auto &Arm = Outcomes.emplace_back();
          // An operation that might do nothing has one empty outcome. Without
          // it, a guarantee made by a constructor would look unconditional.
          if (!Unchanged && take(")")) {
            Unchanged = true;
            continue;
          }
          do {
            StringRef Kind = word();
            if (!take(Kind) || !take("(") || !operation(Arm, Kind) ||
                !take(")"))
              return false;
          } while (take(","));
          if (!take(")"))
            return false;
        } while (take(","));
        if (Outcomes.size() < 2)
          return false;
      } else if (Op == "empty") {
        Path P;
        if (!Trusted || InitiallyEmpty || !isa<CXXConstructorDecl>(F) ||
            word() != "this" || !path(P, Construction) ||
            P.Projections.size() != 1 || !P.Any.isNull())
          return false;
        InitiallyEmpty = typedRegion(P.Projections);
        if (!InitiallyEmpty)
          return false;
      } else if (Op == "clears" || Op == "stores") {
        Path Sink;
        if (!path(Sink) || Sink.Projections.size() != 1 || !Sink.Any.isNull())
          return false;
        auto *A = typedRegion(Sink.Projections);
        if (!A || (Sink.Param >= Offset && !F->getParamDecl(Sink.Param - Offset)
                                                ->getType()
                                                ->isReferenceType()))
          return false;
        bool Views = storedHandle(A->getElement());
        if (Op == "stores") {
          Path Source;
          if (!Views || !take(",") || !path(Source))
            return false;
          Stores.push_back({Sink, {Source}});
        } else {
          if (Views)
            Clears.push_back(Sink);
          else if (!Trusted)
            return false;
          Sink.Destroys = true;
          Kills.push_back(Sink);
        }
      } else if (Op == "relocates") {
        Path P;
        if (!Trusted || !Offset || Relocated || word() != "this" || !path(P) ||
            P.Projections.size() != 1 || !P.Any.isNull() || !take(","))
          return false;
        Relocated = typedRegion(P.Projections);
        if (!Relocated ||
            (!supportedElement(Relocated->getElement()) &&
             !storedHandle(Relocated->getElement())) ||
            (Construct && typedRegion(Construct->Where) != Relocated))
          return false;
        auto *Owner = cast<CXXMethodDecl>(F)->getParent();
        auto *Name = &F->getASTContext().Idents.get(word());
        auto Found = Owner->lookup(Name);
        // A policy shared with the implementation of a free algorithm can
        // be declared alongside the owner instead of as a member alias.
        if (Found.empty() && Owner->getDeclContext()->isFileContext())
          Found = Owner->getDeclContext()->lookup(Name);
        if (!Found.isSingleResult() || !take(word()))
          return false;
        RelocationSource = dyn_cast<TypeAliasTemplateDecl>(Found.front());
        if (!RelocationSource)
          return false;
      } else if (Op == "uses") {
        do {
          Path P;
          if (!path(P) || !P.Part)
            return false;
          Uses.push_back(P);
        } while (take(","));
      } else if (Op == "returns_from") {
        QualType Out = outputType(F);
        auto Names = dependencies(Out);
        do {
          Path P;
          if (Text.split(' ').second.starts_with("= ")) {
            P.ResultPart = dependency(Out, word());
            if (!P.ResultPart || Out->isReferenceType() || !take(word()) ||
                !take("="))
              return false;
          }
          if (!path(P))
            return false;
          QualType In = inputType(F, P.Param);
          // A whole-value result preserves every component, without
          // forcing a generic wrapper to name any of them.
          if (!P.Origin && !P.ResultPart && handle(Out) &&
              !Out->isReferenceType() && P.Any.isNull() &&
              P.Projections.empty() &&
              F->getASTContext().hasSameUnqualifiedType(
                  Out, In.getNonReferenceType())) {
            P.Origin = true;
            if (Names.empty())
              From.push_back(P);
            for (unsigned I = 1; I <= Names.size(); ++I) {
              P.Part = P.ResultPart = I;
              From.push_back(P);
            }
            continue;
          }
          if (Names.size() > 1 && !Out->isReferenceType() && !P.ResultPart)
            return false;
          // Mapping a result component to a handle itself names the
          // handle object's lifetime, not any dependency that it carries.
          P.Object = P.ResultPart && !P.Origin && handle(In) && P.Any.isNull();
          if (!P.Origin && P.Param >= Offset) {
            if (!In->isReferenceType() ||
                (handle(In) && !P.Object && P.Any.isNull() &&
                 !(Trusted && handleAdapter(F))))
              return false;
          }
          From.push_back(P);
        } while (take(","));
      } else if (Op == "rebinds" || Op == "invokes") {
        Path A, B;
        if (Trusted || isa<CXXMethodDecl>(F) || Invoke || Rebind ||
            !F->getReturnType()->isVoidType() ||
            !path(A, Op == "invokes" ? CallbackSlot : Ordinary) || !take(",") ||
            !path(B) || A.Origin || !A.Projections.empty() || !A.Any.isNull() ||
            !B.Origin)
          return false;
        QualType AT = F->getParamDecl(A.Param)->getType();
        QualType BT = F->getParamDecl(B.Param)->getType();
        if (BT->isReferenceType())
          return false;
        if (Op == "invokes") {
          if (External)
            return false;
          Invoke.emplace(A, B);
        } else {
          if (!AT->isLValueReferenceType() ||
              AT.getNonReferenceType().isConstQualified() ||
              !F->getASTContext().hasSameUnqualifiedType(
                  AT.getNonReferenceType(), BT))
            return false;
          Rebind.emplace(A, B);
        }
        // Other formal slots must not alias a writeback target. Keep the
        // callback abstraction limited to by-value handles and scalars.
        for (auto *P : F->parameters())
          if (P != F->getParamDecl(A.Param) && P->getType()->isReferenceType())
            return false;
      } else if (Op == "writes") {
        Path Out, In;
        if (!Trusted || Writes || Offset || !path(Out) || !take(",") ||
            !path(In) || Out.Param == In.Param || Out.Origin || In.Origin ||
            !Out.Projections.empty() || !In.Projections.empty() ||
            !Out.Any.isNull() || !In.Any.isNull())
          return false;
        for (unsigned I : {Out.Param, In.Param}) {
          QualType T = F->getParamDecl(I)->getType();
          if (!supportedHandle(T) || T->isReferenceType() ||
              (!T->isPointerType() && !storedHandle(T)))
            return false;
        }
        Writes = Write{Out.Param, In.Param};
      } else if (Op == "same_sequence" || Op == "disjoint") {
        Path A, B;
        if (!path(A) || !take(",") || !path(B) || !A.Any.isNull() ||
            !B.Any.isNull())
          return false;
        for (Path *P : {&A, &B}) {
          QualType T = inputType(F, P->Param);
          if (P->Origin || dependencies(T).empty())
            continue;
          if (Op == "same_sequence") {
            P->Part = sequencePart(T);
            if (!P->Part)
              return false;
            P->Origin = true;
          } else if (dependencies(T).size() > 1)
            return false;
        }
        (Op == "same_sequence" ? Same : Separate).emplace_back(A, B);
      } else if (!operation(*this, Op))
        return false;
      if (!take(")"))
        return false;
    } while (take(","));
    for (const auto &P : From)
      if (P.Part && !needs(P.Param, P.Part))
        return false;
    if (!outputType(F)->isReferenceType() &&
        dependencies(outputType(F)).size() > 1)
      for (unsigned I = 1; I <= dependencies(outputType(F)).size(); ++I)
        if (!llvm::any_of(From,
                          [I](const Path &P) { return P.ResultPart == I; }))
          return false;
    // Some outcome has to account for the forwarded arguments.
    bool Forwards = Construct || llvm::any_of(Outcomes, [](const Effects &Arm) {
                      return Arm.Construct.has_value();
                    });
    return Text.empty() && (!ForwardPack || Forwards) &&
           (!Construct || !storedHandle(Construct->Type) || Relocated) &&
           (Outcomes.empty() ||
            (!Storage && !Construct && !Assign && Kills.empty())) &&
           (!Relocated || (!Storage && !Assign && Outcomes.empty())) &&
           (!(Rebind || Invoke || Relocated) || Kills.empty());
  }
};

// A root is a variable (possibly a symbolic input) or a temporary. Incoming
// denotes the loan carried by a handle parameter, not its local storage.
struct Place {
  const VarDecl *Root = nullptr;
  const Expr *Temporary = nullptr;
  RegionPath Path;
  bool Incoming = false;
  bool Receiver = false;
  bool Any = false;
  unsigned StoredInput = 0;
  unsigned Part = 0;

  bool sameRoot(const Place &P) const {
    return Root == P.Root && Temporary == P.Temporary &&
           Incoming == P.Incoming && Receiver == P.Receiver &&
           StoredInput == P.StoredInput && Part == P.Part;
  }
  bool operator==(const Place &P) const {
    return sameRoot(P) && Path == P.Path && Any == P.Any;
  }
  bool external() const {
    return Receiver || Incoming ||
           (isa_and_nonnull<ParmVarDecl>(Root) &&
            Root->getType()->isReferenceType());
  }
  bool contains(const Place &P) const {
    return sameRoot(P) &&
           ArrayRef<Projection>(P.Path).take_front(Path.size()).equals(Path);
  }
  // A field of an element and a region owned by an element both require
  // selecting *which* element. A singleton may-path isn't proof of that.
  bool identifiesSequence() const {
    return !Any &&
           (Path.empty() || llvm::all_of(ArrayRef<Projection>(Path).drop_back(),
                                         [](Projection X) {
                                           return isa<const FieldDecl *>(X);
                                         }));
  }
  bool retires(const Place &P, bool Destroy) const {
    // A loan summarized by b.any might be inside b.v.elements. It must
    // participate in kills below b, not just kills of b itself.
    if (P.Any && P.contains(*this))
      return true;
    if (!contains(P))
      return false;
    // A shallow invalidation may relocate the elements, but does not destroy
    // independently allocated descendants. Legacy untyped effects stay deep.
    if (!Any && !Destroy && typedRegion(Path)) {
      for (auto X : ArrayRef<Projection>(P.Path).drop_front(Path.size())) {
        if (auto *A = dyn_cast<const LifetimeOwnsAttr *>(X);
            A && A->getLayout())
          return false;
      }
    }
    return true;
  }
};

// A potential cross-input invalidation belongs to the specific live loan,
// not to the whole function. It crosses joins and loop back edges with that
// loan, and disappears on rebinding. Only a later use exports an obligation.
struct Conflict {
  Place Kill, Loan;
  bool Destroys, Callback;
  bool operator==(const Conflict &C) const {
    return Kill == C.Kill && Loan == C.Loan && Destroys == C.Destroys &&
           Callback == C.Callback;
  }
};

struct StorageFlow {
  Place Before;
  SmallVector<Place, 2> After;
};

struct Value {
  // Multiple simultaneous dependencies form a product, not a union of
  // possible sources. Each component has its own validity and identity.
  std::vector<Value> Parts;
  // Set at argument binding, never a dependency of a handle copy.
  std::optional<Place> Object;
  SmallVector<Place, 2> Sources;
  // A reference to a stored handle needs the slot as well as its target.
  // A copy or a projection through origin() needs only the latter.
  SmallVector<Place, 0> Anchors;
  // An owner reference paired with a cached position cannot follow a
  // transfer of just the allocation.
  bool Pinned = false;
  // The function object overload which bound the trailing arguments of a
  // call, leaving the first argument for a later composition to supply.
  const CXXMethodDecl *Partial = nullptr;
  std::vector<Conflict> Conflicts;
  // A stable reference can select one of several owners. Equal may-sets
  // alone do not imply that two positions have the same sequence.
  std::optional<std::pair<const VarDecl *, unsigned>> Selection;
  SourceLocation Dead;
  const LambdaExpr *Callback = nullptr;
  std::vector<Value> Captures;

  void capture(const Value &V) {
    Captures.push_back(V);
    Sources.append(V.Sources.begin(), V.Sources.end());
  }

  Value() = default;
  explicit Value(Place P) : Sources{P} {}
  static Value input(Place P, QualType T) {
    if (!P.Incoming)
      return Value(P);
    unsigned N = dependencies(T).size();
    Value V;
    V.Object = P;
    V.Object->Incoming = false;
    if (N <= 1) {
      P.Part = N;
      V.Sources.push_back(P);
    } else {
      for (P.Part = 1; P.Part <= N; ++P.Part)
        V.Parts.emplace_back(P);
    }
    return V;
  }
  bool empty() const { return Parts.empty() && Sources.empty(); }
  const Value *part(unsigned I) const {
    if (!I || (I == 1 && Parts.empty()))
      return this;
    return I <= Parts.size() ? &Parts[I - 1] : nullptr;
  }
  bool operator==(const Value &V) const {
    return Parts == V.Parts && Sources == V.Sources && Anchors == V.Anchors &&
           Pinned == V.Pinned && Partial == V.Partial &&
           Selection == V.Selection && Dead == V.Dead &&
           Callback == V.Callback && Captures == V.Captures &&
           Conflicts == V.Conflicts;
  }
  bool hasUniquePath() const {
    return Sources.size() == 1 && Sources.front().identifiesSequence();
  }
  void merge(const Value &V) {
    if (empty()) {
      *this = V;
      return;
    }
    if (!Parts.empty()) {
      assert(Parts.size() == V.Parts.size());
      for (unsigned I = 0; I != Parts.size(); ++I)
        Parts[I].merge(V.Parts[I]);
      return;
    }
    if (Selection != V.Selection || Sources != V.Sources)
      Selection.reset();
    for (Place P : V.Sources)
      if (!llvm::is_contained(Sources, P))
        Sources.push_back(P);
    for (const auto &P : V.Anchors)
      if (!llvm::is_contained(Anchors, P))
        Anchors.push_back(P);
    // Evidence for a deferred call must be present on *every* path.
    // An opaque argument of the very same type has no capture bindings.
    Pinned &= V.Pinned;
    for (const auto &C : V.Conflicts)
      if (!llvm::is_contained(Conflicts, C))
        Conflicts.push_back(C);
    if (Callback != V.Callback || Captures.size() != V.Captures.size()) {
      Callback = nullptr;
      Captures.clear();
    } else {
      for (unsigned I = 0; I < Captures.size(); ++I)
        Captures[I].merge(V.Captures[I]);
    }
    if (!Dead.isValid())
      Dead = V.Dead;
  }
  // Read all old identities before changing any of them. A conditional
  // transfer can give a single allocation several possible current owners.
  void transfer(ArrayRef<StorageFlow> Flows, SourceLocation Loc) {
    if (Dead.isValid())
      return;
    auto rebase = [&](SmallVectorImpl<Place> &Places) {
      SmallVector<Place, 2> Next;
      for (const Place &P : Places) {
        bool Moved = false;
        for (const auto &Flow : Flows) {
          if (P.Any && P.contains(Flow.Before)) {
            Dead = Loc; // The wildcard may straddle the ownership boundary.
            return;
          }
          if (!Flow.Before.contains(P))
            continue;
          if (Pinned)
            Dead = Loc;
          Moved = true;
          Selection.reset();
          for (Place To : Flow.After) {
            To.Path.append(P.Path.begin() + Flow.Before.Path.size(),
                           P.Path.end());
            To.Any = P.Any;
            if (!llvm::is_contained(Next, To))
              Next.push_back(std::move(To));
          }
        }
        if (!Moved && !llvm::is_contained(Next, P))
          Next.push_back(P);
      }
      Places = std::move(Next);
    };
    rebase(Sources);
    if (!Anchors.empty())
      rebase(Anchors);
  }
  Value project(ArrayRef<Projection> R, bool Any = false) const {
    Value Result = *this;
    for (Place &P : Result.Sources) {
      if (!P.Any)
        P.Path.append(R.begin(), R.end());
      if (P.Any || Any)
        Result.Selection.reset();
      P.Any |= Any;
    }
    return Result;
  }
};

// The state of a local borrow aggregate is the product of its field states.
// A slot is storage holding a handle; a Place is what the handle refers to.
// The owning attribute, unlike a field, denotes an entry-allocation witness.
using Slot =
    std::pair<const VarDecl *,
              llvm::PointerUnion<const FieldDecl *, const LifetimeOwnsAttr *>>;
// Track the union of stored handle dependencies in an owned region.
struct Contents {
  bool UnknownPrefix = true;
  // An invariant gives a known *source* for the entire incoming prefix,
  // not an empty prefix. Reading it must not infer a clear or a writeback.
  enum { None, Unchanged, MayRemain } Entry = None;
  Value Payload;
  // A read can be the first mention of a pre-existing loan. Keep earlier
  // potential kills with the unknown prefix, including across back edges.
  SmallVector<Path, 0> PriorKills;

  bool operator==(const Contents &C) const {
    return UnknownPrefix == C.UnknownPrefix && Entry == C.Entry &&
           Payload == C.Payload && PriorKills == C.PriorKills;
  }
  void add(const Value &V) {
    if (Entry == Unchanged)
      Entry = MayRemain;
    Payload.merge(V);
  }
  void merge(const Contents &Other) {
    for (const auto &P : Other.PriorKills)
      if (!llvm::is_contained(PriorKills, P))
        PriorKills.push_back(P);
    UnknownPrefix |= Other.UnknownPrefix;
    Payload.merge(Other.Payload);
    if (Entry != Other.Entry)
      Entry = MayRemain;
  }
};

using CollectionRoot = llvm::PointerUnion<const VarDecl *, const Expr *>;
// A direct collection is identified by its owned region. In a product of
// single-region owners, distinguish even fields of exactly the same type.
using CollectionKey = std::pair<CollectionRoot, Projection>;

struct State {
  std::map<Slot, Value> Loans;
  std::map<CollectionKey, Contents> Collections;
  bool operator==(const State &S) const {
    return Loans == S.Loans && Collections == S.Collections;
  }
  template <class Action> void forEachLoan(Action Visit) {
    auto visit = [&](Value &V) {
      Visit(V);
      for (auto &Capture : V.Captures)
        Visit(Capture);
    };
    for (auto &[Key, Loan] : Loans) {
      visit(Loan);
      for (auto &Part : Loan.Parts)
        visit(Part);
    }
    for (auto &[Key, Data] : Collections)
      visit(Data.Payload);
  }
};
static void join(State &Into, const State &Other);
// Node-based: checking one body can add the contracts of others.
struct Contracts : std::map<const FunctionDecl *, Contract> {
  llvm::SmallPtrSet<const FunctionDecl *, 16> Seen;
};
void addContracts(Sema &S, Contracts &Specs);

// The initial destruction contract permits retiring owned descendants, but
// no effects through external borrows. Prove that recursively for the live
// elements, fields and bases. This is a type graph, not an object traversal:
// Node { buffer<Node> children; } only needs to be checked once per type.
bool localDestruction(QualType T, const Contracts &Specs,
                      llvm::SmallPtrSetImpl<const CXXRecordDecl *> &Seen) {
  while (auto *Array = dyn_cast<ArrayType>(T.getCanonicalType()))
    T = Array->getElementType();
  if (T->isScalarType() || T->isReferenceType())
    return true;
  const auto *D = record(T);
  if (!D || D->isUnion())
    return false;
  if (!Seen.insert(D).second)
    return true;
  for (auto *A : D->specific_attrs<LifetimeOwnsAttr>())
    if (!localDestruction(A->getElement(), Specs, Seen))
      return false;
  if (D->hasUserDeclaredDestructor()) {
    auto *Dtor = D->getDestructor();
    if (!Dtor || Dtor->isDeleted() || Dtor->isVirtual() || !available(Dtor))
      return false;
    bool Trusted = hasEmptyTrustedContract(Dtor);
    // An audited destructor covers the entire opaque representation,
    // including unions, but not the element destructors checked above.
    if (Trusted && D->hasAttr<LifetimeOwnsAttr>())
      return true;
    if (!Dtor->isDefaulted()) {
      auto I = Specs.find(Dtor->getCanonicalDecl());
      if (!Trusted && (I == Specs.end() || I->second.Contextual ||
                       !I->second.Kills.empty() || !Dtor->hasBody()))
        return false;
    }
  }
  for (const auto &B : D->bases())
    if (!localDestruction(B.getType(), Specs, Seen))
      return false;
  for (auto *Field : D->fields())
    if (!localDestruction(Field->getType(), Specs, Seen))
      return false;
  return true;
}

class Checker {
  Sema &S;
  Contracts &Specs;
  const FunctionDecl *Function;
  Contract &Spec;
  SmallVector<Value, 4> Inputs;
  State Memory;
  std::map<Slot, Value> &Slots = Memory.Loans;
  struct Witness {
    Slot Key;
    Inference::Flow Flow;
  };
  struct Sink {
    CollectionKey Key;
    Path Target;
    std::optional<Contents> Exits;
    std::optional<Path> RequiredSource;
  };
  SmallVector<Sink, 0> Sinks;
  void trackContents(CollectionRoot Root, QualType T,
                     std::optional<unsigned> Input = std::nullopt);
  void trackRegions(CollectionRoot Root, ArrayRef<RegionPath> Paths,
                    std::optional<unsigned> Input = std::nullopt);
  void checkInvariant(const Value &Storage, const Value &Source,
                      SourceLocation Loc);
  void checkStores(SourceLocation Loc, bool Returning);
  void checkOwnerResult(const Expr *E, SourceLocation Loc);
  void finishStores(SourceLocation Loc);
  SmallVector<Witness, 0> Witnesses;
  bool MovedInput = false;
  void trackStorage();
  void finishStorage();
  bool trackable(const Place &P) const;
  void renameStorage(ArrayRef<StorageFlow> Flows, SourceLocation Loc);
  // A reference to an iterator designates the slot, not a copy of the loan.
  llvm::DenseMap<const VarDecl *, Slot> Aliases;
  bool Failed = false;
  unsigned Steps = 0;
  unsigned Mutations = 0;
  // The current element of a range, if it is a temporary. Moving from it is
  // not an effect that another argument of the same call could observe.
  const Expr *Consumed = nullptr;
  bool consumes(const Place &P) const {
    return Consumed && P.sameRoot(Place{nullptr, Consumed});
  }
  struct LoopFrame {
    State &Exit;
    SmallVector<const VarDecl *, 4> Locals;
  };
  LoopFrame *Loop = nullptr;
  SmallVector<SourceLocation, 2> Calls;
  const ReturnStmt *CallbackResult = nullptr;
  // Operands of an operation resolved by Sema on behalf of a contract.
  llvm::DenseMap<const Expr *, Slot> Operands;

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
  Path inputPath(const Place &P, SourceLocation Loc) {
    if (auto *L = dyn_cast_or_null<StringLiteral>(P.Temporary)) {
      Path Static{0};
      Static.Literal = L;
      return Static;
    }
    for (unsigned I = 0; I < Inputs.size(); ++I) {
      if (Inputs[I].Object && P == *Inputs[I].Object) {
        Path Storage{I};
        Storage.Object = true;
        return Storage;
      }
      if (auto *V = Inputs[I].part(P.Part);
          V && !V->Sources.empty() && P.sameRoot(V->Sources.front())) {
        bool Origin =
            P.Incoming && I < Function->getNumParams() + hasReceiver(Function);
        Path Result{I, Origin, P.Path};
        Result.Part = P.Part;
        Result.BoundAny = P.Any;
        return Result;
      }
    }
    error(Loc, "cannot express a dependent lifetime requirement");
    return {0};
  }

  // A caller can discharge a survival requirement, propagate it through
  // another summary, or reject the call. A known overlap cannot be deferred.
  void requireSurvival(const Place &K, bool Destroys, const Place &Loan,
                       SourceLocation Loc, SourceLocation Use, bool Callback) {
    if (Failed)
      return;
    if (K.sameRoot(Loan)) {
      if (!K.retires(Loan, Destroys))
        return;
    } else if (!overlaps(K, Loan)) {
      return;
    } else if (Spec.Infer) {
      Path Kill = inputPath(K, Loc), Used = inputPath(Loan, Loc);
      Kill.Destroys = Destroys;
      if (llvm::any_of(Spec.Infer->Requires, [&](const auto &R) {
            return R.Kill == Kill && R.Use == Used;
          }))
        return;
      if (Spec.Infer->Requires.size() >= 4096) {
        error(Loc, "too many dependent lifetime requirements");
        return;
      }
      Spec.Infer->Requires.push_back({Kill, Used, Use, Callback});
      return;
    }
    error(Loc,
          Callback
              ? "callback may invalidate a dependency used after invocation"
              : "argument may be invalidated before use");
    if (Loc != Use)
      S.Diag(Use, diag::note_place_set)
          << (Callback ? "dependency must survive the callback for this use"
                       : "dependency must still be valid for this use");
  }

  void use(const Value &V, SourceLocation Loc,
           const IdentifierInfo *Name = nullptr) {
    for (const auto &Part : V.Parts)
      use(Part, Loc);
    if (V.Pinned)
      for (const auto &Capture : V.Captures)
        use(Capture, Loc);
    for (const auto &Source : V.Sources) {
      if (!Source.Part || Failed)
        continue;
      auto P = inputPath(Source, Loc);
      if (Failed)
        return;
      if (Spec.Infer) {
        P.Projections.clear();
        if (!llvm::is_contained(Spec.Uses, P))
          Spec.Uses.push_back(P);
      } else if (!Spec.needs(P.Param, P.Part))
        error(Loc, "dependency use is not covered by 'uses'");
    }
    if (V.Dead.isValid() && !Failed) {
      if (Name)
        error(Loc, "use of invalidated dependency '" +
                       regionName(Name->getName()) + "'");
      else
        error(Loc, "use of invalidated dependency");
      S.Diag(V.Dead, diag::note_place_set) << "dependency invalidated here";
    }
    for (const auto &C : V.Conflicts)
      requireSurvival(C.Kill, C.Destroys, C.Loan, Loc, Loc, C.Callback);
  }
  static Value bind(const Path &P, ArrayRef<Value> Args) {
    if (P.Literal)
      return Value(Place{nullptr, P.Literal});
    if (P.Object) {
      const auto &Object = Args[P.Param].Object;
      return Object ? Value(*Object) : Value{};
    }
    const auto *Part = Args[P.Param].part(P.Part);
    if (!Part)
      return {};
    const Value &V = *Part;
    if (P.Origin && !V.Anchors.empty()) {
      Value Target = V;
      Target.Anchors.clear();
      return Target;
    }
    if (P.BoundAny ||
        (!P.Any.isNull() && P.Any->isRecordType() && !handle(P.Any)))
      return V.project(P.Projections, true);
    return P.Projections.empty() ? V : V.project(P.Projections);
  }
  // A wildcard is still a wildcard when we can bound its storage more
  // precisely. For a closed representation consisting solely of pointers
  // into typed scalar regions, only the matching regions can lend a scalar.
  // Otherwise (in particular for an incomplete class) keep the entire tree.
  Value bindResult(const Path &P, ArrayRef<Value> Args, QualType Result) const {
    if (P.Any.isNull())
      return bind(P, Args);
    const auto *D = record(P.Any);
    if (!D || !D->hasAttr<LifetimeOwnsAttr>() || D->getNumBases() ||
        D->hasAttr<LifetimeRegionAttr>() ||
        D->hasAttr<LifetimeRegionAliasAttr>() ||
        !llvm::all_of(D->fields(), [](const FieldDecl *F) {
          return F->getType()->isPointerType() &&
                 F->hasAttr<LifetimePointsIntoAttr>();
        }))
      return bind(P, Args);
    QualType Target = Result.getNonReferenceType();
    if (Target->isPointerType())
      Target = Target->getPointeeType();
    if (!Target->isArithmeticType())
      return bind(P, Args);
    Value Base = Args[P.Param].project(P.Projections);
    Value Narrow;
    for (auto *A : D->specific_attrs<LifetimeOwnsAttr>()) {
      if (!A->getElement()->isArithmeticType())
        return bind(P, Args);
      if (S.Context.hasSameUnqualifiedType(Target, A->getElement()))
        Narrow.merge(Base.project(Projection(A), true));
    }
    return Narrow.Sources.empty() ? bind(P, Args) : Narrow;
  }
  bool same(const Value &A, const Value &B) const {
    if (A.Sources.empty() || B.Sources.empty())
      return false;
    if (A.Sources == B.Sources &&
        (A.hasUniquePath() || (A.Selection && A.Selection == B.Selection)))
      return true;
    for (auto &[X, Y] : Spec.Same) {
      auto L = bind(X, Inputs), R = bind(Y, Inputs);
      if ((A == L && B == R) || (A == R && B == L))
        return true;
    }
    return false;
  }
  bool requireSame(const Value &A, const Value &B, SourceLocation Loc) {
    if (same(A, B))
      return true;
    // Equal possible sources don't identify which subowner was selected.
    // Only defer a comparison of two independent, named sequence inputs.
    if (!Spec.Infer || !A.hasUniquePath() || !B.hasUniquePath())
      return false;
    const Place &P = A.Sources.front(), &Q = B.Sources.front();
    if (!P.external() || !Q.external() || P.sameRoot(Q))
      return false;
    auto Pair = std::make_pair(inputPath(P, Loc), inputPath(Q, Loc));
    if (!llvm::is_contained(Spec.Same, Pair))
      Spec.Same.push_back(Pair);
    return true;
  }
  bool overlaps(Place A, Place B) const {
    if (A.sameRoot(B))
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
  // In particular, returns_from(v) must not conceal a dependency on v.elements.
  bool covered(Place P, ArrayRef<Path> Allowed, bool NeedsDestroy = false,
               unsigned ResultPart = 0) const {
    for (const Path &X : Allowed) {
      if ((ResultPart && X.ResultPart != ResultPart) ||
          (NeedsDestroy && !X.Destroys))
        continue;
      Value V = bind(X, Inputs);
      if (V.Sources.empty())
        continue;
      Place Bound = V.Sources.front();
      if (Bound == P || ((X.Destroys || Bound.Any) && Bound.contains(P)))
        return true;
    }
    return false;
  }
  bool canDestroy(QualType T) const {
    llvm::SmallPtrSet<const CXXRecordDecl *, 8> Seen;
    return localDestruction(T, Specs, Seen);
  }
  bool owner(QualType T) const { return region(T) && canDestroy(T); }
  bool supportedObject(QualType T) const;

  bool Visiting = false;
  SmallVector<const CXXMethodDecl *, 4> Delegates;
  SmallVector<const FunctionDecl *, 4> Projections;
  const Value *Destination = nullptr;
  // Owners whose operations are waiting for a constructor or an assignment.
  SmallVector<std::pair<Value, const CXXRecordDecl *>, 2> Operating;
  Value delegate(const CXXMethodDecl *Method, const Value *Site,
                 ArrayRef<Value> Args, SourceLocation Loc);
  void applyEffects(const Effects &E, const FunctionDecl *F,
                    ArrayRef<Value> Args, SourceLocation Loc,
                    const Value *Init = nullptr);

  // Each arm sees the same live loans. Accumulate possible effects in the
  // summary, but join the slot states only after checking each outcome.
  template <class Range, class Action>
  void checkChoice(const Range &Arms, Action Check) {
    assert(!Arms.empty());
    if (Arms.size() == 1) {
      Check(Arms.front());
      return;
    }
    State Entry = Memory, Exits;
    for (auto [I, Arm] : llvm::enumerate(Arms)) {
      if (I)
        Memory = Entry;
      Check(Arm);
      if (Failed)
        return;
      if (I)
        join(Exits, Memory);
      else
        Exits = std::move(Memory);
    }
    Memory = std::move(Exits);
  }
  void construct(ArrayRef<Projection> Where, QualType T, const Value *Base,
                 ArrayRef<QualType> Refs, ArrayRef<Value> Forwarded,
                 SourceLocation Loc);
  Contents *contents(const Value &Storage, SourceLocation Loc);
  Value readStored(const Value &Storage, bool All, SourceLocation Loc);
  Value makeHandle(QualType T, const Value *Site, ArrayRef<QualType> Refs,
                   ArrayRef<Value> Args, SourceLocation Loc);
  Contents snapshot(const Value &Storage, const Contents &Data,
                    SourceLocation Loc);
  void copyElements(const Contract::Copy &Copy, const FunctionDecl *F,
                    ArrayRef<Value> Args, const Value *Init,
                    SourceLocation Loc);
  void copyRange(const Contract::Copy &Copy, const FunctionDecl *F,
                 const Value &Range, const Value *Base, SourceLocation Loc);
  void relocate(const Contract &C, const Value &Base, SourceLocation Loc);
  void invokeOne(const Contract::Choice &C, const FunctionDecl *F,
                 ArrayRef<Value> Args, SourceLocation Loc);
  void protect(const Place &K, const Value &Loan, bool Destroys,
               SourceLocation Loc, StringRef Message) {
    for (const Place &P : Loan.Sources) {
      if (Spec.Infer && !K.sameRoot(P))
        requireSurvival(K, Destroys, P, Loc, Loc, false);
      else if (K.sameRoot(P) ? K.retires(P, Destroys) : overlaps(K, P))
        error(Loc, Message);
    }
  }
  // An operation that runs an element's constructor or assignment goes on to
  // use its own representation. Protect the owner and all of its regions, not
  // just the element. An element's interior isn't part of either.
  void protectOwners(const Place &K, bool Destroys, SourceLocation Loc) {
    auto *Region = typedRegion(K.Path);
    for (const auto &[Owner, Record] : Operating) {
      StringRef Message =
          isa<CXXConstructorDecl>(Delegates.back())
              ? "constructor may invalidate the owner that called it"
              : "assignment may invalidate the owner that called it";
      auto check = [&](const Value &V, bool MayAlias) {
        Value Relevant = V;
        llvm::erase_if(Relevant.Sources, [&](const Place &P) {
          return !K.sameRoot(P) && !MayAlias;
        });
        protect(K, Relevant, Destroys, Loc, Message);
      };
      // Distinct inputs can only name the same region, or have one region
      // contain the other's owner. Scalars don't contain owners.
      check(Owner, !Region || !Region->getElement()->isScalarType());
      for (auto *A : Record->specific_attrs<LifetimeOwnsAttr>())
        check(Owner.project(Projection(A)), !Region || Region == A);
    }
  }
  void kill(const Value &V, const Path &Effect, SourceLocation Loc,
            ArrayRef<Value> Forwarded) {
    if (!llvm::all_of(V.Sources, [&](const Place &P) { return consumes(P); }))
      ++Mutations;
    bool NeedsDestroy = false;
    if (Effect.Destroys) {
      QualType Element = typedRegion(Effect.Projections)->getElement();
      if (!canDestroy(Element)) {
        error(Loc, "element destruction is not known to be confined to its "
                   "ownership tree");
        return;
      }
      // For scalar elements destruction and invalidation have identical
      // effects.
      NeedsDestroy = !Element->isScalarType();
    }
    for (const Place &K : V.Sources) {
      // The forwarding references bind before destruction, but even a
      // by-value constructor parameter is initialized *after* destruction.
      for (const auto &Arg : Forwarded)
        protect(K, Arg, Effect.Destroys, Loc,
                "construction argument may be invalidated before use");
      if (Destination)
        protect(K, *Destination, Effect.Destroys, Loc,
                isa<CXXConstructorDecl>(Delegates.back())
                    ? "constructor may invalidate its destination storage"
                    : "assignment may invalidate its destination storage");
      if (!Failed && !Delegates.empty())
        protectOwners(K, Effect.Destroys, Loc);
      if (Failed)
        return;
      bool OwnCleanup =
          isa<CXXDestructorDecl>(Function) && K.Receiver && !K.Incoming;
      if (Spec.Infer && K.external() && !Failed) {
        Path P = inputPath(K, Loc);
        if (K.Any) {
          error(Loc, "cannot infer a wildcard invalidation target");
          return;
        }
        P.Destroys = Effect.Destroys;
        if (!covered(K, Spec.Kills, NeedsDestroy))
          Spec.Kills.push_back(P);
        for (auto &[Key, Data] : Memory.Collections)
          if (Data.UnknownPrefix && !llvm::is_contained(Data.PriorKills, P))
            Data.PriorKills.push_back(P);
      }
      if (K.external() && !OwnCleanup && !covered(K, Spec.Kills, NeedsDestroy))
        error(Loc,
              NeedsDestroy
                  ? "destruction is not covered by the function contract"
                  : "invalidation is not covered by the function contract");
      Memory.forEachLoan([&](Value &Loan) {
        if (Loan.Dead.isValid())
          return;
        for (const Place &P :
             llvm::concat<const Place>(Loan.Sources, Loan.Anchors)) {
          // Killing an interior spares its own ancestor, but a different
          // parameter might itself refer to an object in that interior.
          if (K.sameRoot(P) ? !K.retires(P, Effect.Destroys) : !overlaps(K, P))
            continue;
          if (!Spec.Infer || K.sameRoot(P)) {
            Loan.Dead = Loc;
            break;
          }
          Conflict C{K, P, Effect.Destroys,
                     Visiting || Spec.Infer->Callable != nullptr};
          if (!llvm::is_contained(Loan.Conflicts, C))
            Loan.Conflicts.push_back(C);
        }
      });
    }
  }
  void expire(const VarDecl *Root, SourceLocation Loc) {
    Memory.forEachLoan([&](Value &V) {
      for (const Place &P : llvm::concat<const Place>(V.Sources, V.Anchors))
        if (P.Root == Root && !P.external() && !V.Dead.isValid() &&
            !isa_and_nonnull<StringLiteral>(P.Temporary))
          V.Dead = Loc;
    });
    if (!Root)
      for (auto I = Memory.Collections.begin();
           I != Memory.Collections.end();) {
        if (isa_and_present<const Expr *>(I->first.first))
          I = Memory.Collections.erase(I);
        else
          ++I;
      }
  }
  Slot slot(const Expr *E) const {
    E = E->IgnoreParenImpCasts();
    if (auto *Ref = dyn_cast<DeclRefExpr>(E)) {
      if (auto *D = dyn_cast<VarDecl>(Ref->getDecl())) {
        auto I = Aliases.find(D);
        return I == Aliases.end() ? Slot{D, nullptr} : I->second;
      }
    }
    if (auto *M = dyn_cast<MemberExpr>(E)) {
      auto *Base = dyn_cast<DeclRefExpr>(M->getBase()->IgnoreParenImpCasts());
      auto *Field = dyn_cast<FieldDecl>(M->getMemberDecl());
      if (Base && Field && !M->isArrow())
        return {dyn_cast<VarDecl>(Base->getDecl()), Field};
    }
    return {};
  }
  Value assign(const Expr *LHS, const Expr *RHS) {
    Value V = eval(RHS);
    if (!handle(LHS->getType()))
      return eval(LHS); // Built-in assignment yields the left-hand lvalue.
    if (storedHandle(LHS->getType()))
      if (auto *Access = dyn_cast<CallExpr>(LHS->IgnoreParenImpCasts()))
        return call(Access, &V);
    return store(LHS, V);
  }
  Value store(const Expr *LHS, Value V) {
    Slot D = slot(LHS);
    bool Output = Spec.Rebind &&
                  D.first == Function->getParamDecl(Spec.Rebind->first.Param);
    if (!D.first || !Slots.count(D) ||
        (D.first->getType()->isReferenceType() && !Output) || V.empty()) {
      error(LHS->getExprLoc(), "unmodeled write through a handle slot");
      return {};
    }
    ++Mutations;
    V.Anchors.clear();
    Slots[D] = V;
    return V;
  }

  void reportContract() const;
  void checkResult(const Expr *E, SourceLocation Loc) {
    Value V = eval(E);
    if (V.Parts.empty())
      return checkResultPart(V, Loc, 0);
    for (unsigned I = 0; I < V.Parts.size(); ++I)
      checkResultPart(V.Parts[I], Loc, I + 1);
  }
  void checkResultPart(const Value &V, SourceLocation Loc, unsigned Part) {
    if (V.Pinned)
      error(Loc, "cannot export a parent-dependent handle");
    if (V.Callback) {
      if (!Spec.Infer || V.Callback->capture_size() ||
          !handle(Function->getReturnType()) ||
          (Spec.Infer->ReturnedProjection &&
           Spec.Infer->ReturnedProjection != V.Callback))
        error(Loc, "cannot export a captured projection");
      else
        Spec.Infer->ReturnedProjection = V.Callback;
    }
    if (V.Sources.empty())
      error(Loc, "cannot establish result origin");
    QualType T = Function->getReturnType();
    if (Spec.Infer && T->isReferenceType() && storedHandle(T)) {
      if (V.Anchors.empty())
        error(Loc, "cannot establish returned handle slot");
      for (const auto &A : V.Anchors) {
        if (!A.external()) {
          error(Loc, "returned handle slot belongs to a local object");
          return;
        }
        Path Anchor = inputPath(A, Loc);
        if (!llvm::is_contained(Spec.Infer->Anchors, Anchor))
          Spec.Infer->Anchors.push_back(Anchor);
      }
    }
    for (Place P : V.Sources) {
      if ((!P.external() &&
           !(Spec.Infer && isa_and_nonnull<StringLiteral>(P.Temporary))) ||
          (!Spec.Infer && !covered(P, Spec.From, false, Part)))
        error(Loc, "result dependency is not covered by 'from'");
      else if (Spec.Infer) {
        Path Source = inputPath(P, Loc);
        Source.ResultPart = Part;
        if (!llvm::is_contained(Spec.From, Source))
          Spec.From.push_back(Source);
      }
    }
  }
  void transfer(const Contract::Transfer &Move, ArrayRef<Value> Args,
                const Value *Object, bool Initializing, SourceLocation Loc);
  Value adapt(const Contract &C, const FunctionDecl *F, ArrayRef<Value> Args,
              SourceLocation Loc, const Value *Init);
  Value compose(const FunctionDecl *F, const Value &Range, const Value &Bound,
                SourceLocation Loc);
  Value readProjected(const Value &Range, QualType Element, SourceLocation Loc,
                      const Value *Init);
  Value eval(const Expr *E, const Value *Init = nullptr);
  // Delay reading a named handle passed by reference until the selected
  // operation supplies its requirements. Never skip evaluating a call,
  // conversion or by-value copy in order to do this.
  Value argument(const Expr *E) {
    if (!E->isGLValue() || !handle(E->getType()))
      return eval(E);
    // IgnoreParenImpCasts would drop the materialization itself.
    auto *Base = E->IgnoreParens();
    while (auto *C = dyn_cast<ImplicitCastExpr>(Base)) {
      if (C->getCastKind() != CK_NoOp)
        break;
      Base = C->getSubExpr()->IgnoreParens();
    }
    // The place denoted by an operand is not that of any expression here.
    if (auto It = Operands.find(Base); It != Operands.end()) {
      const Value &V = Slots.at(It->second);
      if (V.Parts.empty())
        use(V, E->getExprLoc());
      return V;
    }
    auto Key = slot(Base);
    Value V;
    if (isa<DeclRefExpr, MemberExpr>(Base) && Slots.count(Key) &&
        !Slots.at(Key).Parts.empty())
      V = Slots.at(Key);
    else
      V = eval(E);
    V.Object.reset();
    if (auto *Temp = dyn_cast<MaterializeTemporaryExpr>(Base))
      V.Object =
          Place{dyn_cast_or_null<VarDecl>(Temp->getExtendingDecl()), Temp};
    else if (Key.first && !Key.second && V.Anchors.empty())
      V.Object = Place{Key.first};
    return V;
  }
  Value call(const CallExpr *E, const Value *Replacement = nullptr,
             const Value *Init = nullptr);
  Value replaceElement(const CallExpr *E, ArrayRef<Value> Args,
                       Value Replacement);
  Value apply(const FunctionDecl *F, ArrayRef<Value> Args, SourceLocation Loc,
              const CallExpr *Call = nullptr, const Value *Init = nullptr);
  // A repeated operation may execute zero times. Recheck its inputs after
  // each iteration and join the loop-carried state to a fixed point.
  template <class Action> void repeat(SourceLocation Loc, Action Step) {
    for (unsigned N = 0; N != 64; ++N) {
      State Before = Memory;
      Step();
      if (Failed)
        return;
      State Next = Before;
      join(Next, Memory);
      Memory = std::move(Next);
      if (Memory == Before)
        return;
    }
    error(Loc, "repeated operation did not converge");
  }
  void applyWrites(const Contract::Write &W, const FunctionDecl *F,
                   ArrayRef<Value> Args, SourceLocation Loc);
  void applyCallback(const CallExpr *Call, const ParmVarDecl *Callback,
                     const Value &Closure, Value Protected);
  void checkExit(SourceLocation Loc, bool Returning = false) {
    if (!Failed)
      checkStores(Loc, Returning);
    for (auto &W : Witnesses) {
      const Value &V = Slots.at(W.Key);
      if (V.Dead.isValid()) {
        W.Flow.MayDie = true;
        continue;
      }
      for (const Place &P : V.Sources) {
        // The result is a destination in its own right. Other local owners,
        // including value parameters, are destroyed on the way out.
        Path Out{Path::Result, false, P.Path};
        if (P.external() && trackable(P))
          Out = inputPath(P, Loc);
        else if (!Returning || !P.sameRoot(Place{}) || P.Any ||
                 !llvm::is_contained(Spec.Infer->ResultRegions, P.Path)) {
          W.Flow.MayDie = true;
          continue;
        }
        if (!llvm::is_contained(W.Flow.After, Out))
          W.Flow.After.push_back(Out);
      }
    }
    if (!Spec.Rebind || Failed)
      return;
    auto [Out, Source] = *Spec.Rebind;
    auto *P = Function->getParamDecl(Out.Param);
    if (!(Slots.at({P, nullptr}) == bind(Source, Inputs)))
      error(Loc, "writeback does not establish the declared origin");
  }
  void initProduct(const Value &Local, const Expr *Init);
  bool declareOwners(const VarDecl *V);
  bool declareAggregate(const VarDecl *V);
  bool declareCarrier(const VarDecl *V);
  void declare(const VarDecl *V);
  void leave(const Stmt *St, SourceLocation End);
  bool statement(const Stmt *St);
  bool substatement(const Stmt *St) {
    bool FallsThrough = statement(St);
    // A declaration used as a controlled statement has an implicit block
    // scope. Close it before merging with the other arm or the back edge.
    if (isa_and_nonnull<DeclStmt>(St))
      leave(St, St->getEndLoc());
    return FallsThrough;
  }
  void contextual(const FunctionDecl *F, const CallExpr *E,
                  ArrayRef<Value> Args, const Value *Closure = nullptr);

public:
  Checker(Sema &S, Contracts &Specs, const FunctionDecl *F, Contract &C)
      : S(S), Specs(Specs), Function(F), Spec(C) {}
  void run() {
    if (Spec.Infer) {
      if (Spec.Infer->Status != Inference::Pending)
        return;
      Spec.Infer->Status = Inference::Computing;
    }
    llvm::scope_exit Finish([&] {
      if (Spec.Infer)
        Spec.Infer->Status = Failed ? Inference::Invalid : Inference::Complete;
    });
    if (Spec.Infer && Spec.Infer->OwnerParameter &&
        !canDestroy(Spec.Infer->OwnerParameter->getType())) {
      error(Spec.Infer->OwnerParameter->getLocation(),
            "owner parameter requires verified destruction");
      return;
    }
    if (hasReceiver(Function)) {
      Place Self;
      Self.Receiver = true;
      Self.Incoming = handle(
          cast<CXXMethodDecl>(Function)->getFunctionObjectParameterType());
      Inputs.push_back(Value::input(Self, inputType(Function, 0)));
      Slots[{}] = Inputs.back();
      trackContents(
          nullptr,
          cast<CXXMethodDecl>(Function)->getFunctionObjectParameterType(), 0);
    }
    for (auto *P : Function->parameters()) {
      Place Root{P};
      Root.Incoming = handle(P->getType());
      Inputs.push_back(Value::input(Root, P->getType()));
      if (Root.Incoming || P->getType()->isReferenceType())
        Slots[{P, nullptr}] = Inputs.back();
      if (P->getType()->isReferenceType())
        trackContents(P, P->getType(), Inputs.size() - 1);
    }
    if (Spec.Infer) {
      trackRegions(nullptr, Spec.Infer->ResultRegions, Path::Result);
      trackStorage();
    }
    if (Spec.Infer && Spec.Infer->Callable) {
      Value Closure;
      for (auto *V : Spec.Infer->Captures) {
        Place Capture{V};
        Capture.Incoming = true;
        Inputs.emplace_back(Capture);
        Slots[{V, nullptr}] = Inputs.back();
        Closure.capture(Inputs.back());
      }
      Slots[{Spec.Infer->Callable, nullptr}] = Closure;
    }
    if (auto *Ctor = dyn_cast<CXXConstructorDecl>(Function);
        Ctor && !handle(Ctor->getFunctionObjectParameterType())) {
      for (auto *Init : Ctor->inits()) {
        if (!Init->isMemberInitializer()) {
          error(Init->getSourceLocation(),
                "unsupported constructor initializer");
          return;
        }
        if (hasReceiver(Ctor)) {
          Value Field = Inputs.front().project(Projection(Init->getMember()));
          eval(Init->getInit(), &Field);
          expire(nullptr, Init->getSourceLocation());
        } else
          statement(Init->getInit());
      }
    } else if (Ctor && !dependencies(outputType(Ctor)).empty()) {
      // Each representation pointer must establish its own named result.
      // No later initializer may invalidate an already established field.
      auto *D = Ctor->getParent();
      auto *Body = dyn_cast<CompoundStmt>(Ctor->getBody());
      if (!Body || !Body->body_empty() || D->getNumBases() ||
          Ctor->getNumCtorInitializers() !=
              std::distance(D->field_begin(), D->field_end())) {
        error(Ctor->getLocation(), "unsupported dependency initialization");
        return;
      }
      SmallVector<bool, 4> Seen(dependencies(outputType(Ctor)).size());
      for (auto *Init : Ctor->inits()) {
        auto *Field = Init->getMember();
        auto *A = Field ? Field->getAttr<LifetimePointsIntoAttr>() : nullptr;
        unsigned Part =
            A ? dependency(outputType(Ctor), A->getRegion()->getName()) : 0;
        if (!Part || !Field->getType()->isPointerType()) {
          error(Init->getSourceLocation(),
                "expected a pointer mapped to a dependency");
          return;
        }
        Seen[Part - 1] = true;
        Value V = eval(Init->getInit());
        if (Mutations || Failed) {
          error(Init->getSourceLocation(),
                "unsupported dependency initialization");
          return;
        }
        checkResultPart(V, Init->getSourceLocation(), Part);
      }
      if (llvm::is_contained(Seen, false))
        error(Ctor->getLocation(), "incomplete result dependencies");
    } else if (Ctor) {
      // Constructor initializers execute outside the CompoundStmt. The new
      // handle's carried loan is the result, even though the return type is
      // void.
      auto *Field = handleField(Ctor->getParent());
      // A nonempty body could invalidate the loan after we check its source.
      auto *Body = dyn_cast<CompoundStmt>(Ctor->getBody());
      if (!Field || !Body || !Body->body_empty() ||
          Ctor->getNumCtorInitializers() != 1 ||
          (*Ctor->init_begin())->getMember() != Field) {
        error(Ctor->getLocation(), "unsupported handle initialization");
        return;
      }
      auto *Init = (*Ctor->init_begin())->getInit();
      checkResult(Init, Init->getExprLoc());
    }
    if (statement(Function->getBody()))
      checkExit(Function->getBody()->getEndLoc());
    if (Spec.Infer && !Failed) {
      if (MovedInput || Spec.Infer->OwnerParameter)
        finishStorage();
      finishStores(Function->getEndLoc());
      QualType T = Function->getReturnType();
      if (Spec.From.empty() && (T->isReferenceType() || handle(T)))
        error(Function->getLocation(), "cannot infer result origin");
      else if (!S.getDiagnostics().isIgnored(diag::remark_place_set_contract,
                                             Function->getLocation()))
        reportContract();
    }
  }
};

void Checker::reportContract() const {
  std::string Text;
  llvm::raw_string_ostream OS(Text);
  auto plain = [&](const Path &P) {
    if (P.Literal) {
      OS << "static-storage";
      return;
    }
    if (P.ResultPart)
      OS << regionName(
                dependencies(outputType(Function))[P.ResultPart - 1]->getName())
         << " = ";
    if (P.Origin && !P.Part)
      OS << "origin(";
    if (P.Param == Path::Result)
      OS << "result";
    else if (hasReceiver(Function) && !P.Param)
      OS << "this";
    else if (unsigned I = P.Param - hasReceiver(Function);
             I < Function->getNumParams()) {
      auto *D = Function->getParamDecl(I);
      if (D->getIdentifier())
        OS << D->getName();
      else
        OS << "arg" << I;
    } else {
      auto *V = Spec.Infer->Captures[I - Function->getNumParams()];
      OS << Spec.Infer->Callable->getName() << ".capture(" << V->getName()
         << ')';
    }
    if (P.Part)
      OS << '.'
         << regionName(dependencies(inputType(Function, P.Param))[P.Part - 1]
                           ->getName());
    else if (P.Origin)
      OS << ')';
    for (auto X : P.Projections) {
      OS << '.';
      if (auto *D = dyn_cast<const FieldDecl *>(X))
        OS << D->getName();
      else if (auto *A = dyn_cast<const LifetimeOwnsAttr *>(X)) {
        OS << regionName(A->getRegion()->getName());
        if (A->getPackIndex() >= 0)
          OS << '[' << A->getPackIndex() << ']';
      } else
        OS << regionName(
            cast<const LifetimeRegionAttr *>(X)->getRegion()->getName());
    }
    if (P.BoundAny)
      OS << ".any";
  };
  auto read = [&](const StoredRead &R) {
    plain(R.Collection);
    OS << (R.All ? "[all]" : "[*]");
  };
  auto path = [&](const Path &P) {
    unsigned Base = Function->getNumParams() + hasReceiver(Function) +
                    Spec.Infer->Captures.size();
    if (P.Param < Base || P.Literal || P.Param == Path::Result)
      return plain(P);
    OS << "origin(";
    read(Spec.Infer->Reads[P.Param - Base]);
    OS << ')';
  };
  auto clause = [&](StringRef Name, const Path &A, const Path *B = nullptr) {
    if (!Text.empty())
      OS << ", ";
    OS << Name << '(';
    path(A);
    if (B) {
      OS << ", ";
      path(*B);
    }
    OS << ')';
  };
  auto effect = [](const Path &P) {
    return P.Destroys ? "destroys" : "invalidates";
  };
  for (const Path &P : Spec.Uses) {
    unsigned Count = dependencies(inputType(Function, P.Param)).size();
    for (unsigned I = 1; I <= Count; ++I)
      if (!Spec.needs(P.Param, I)) {
        clause("uses", P);
        break;
      }
  }
  for (const Path &P : Spec.Kills)
    clause(effect(P), P);
  for (const auto &[A, B] : Spec.Separate)
    clause("disjoint", A, &B);
  auto position = [&](const Path &P) {
    if (P.Origin && P.Projections.empty() &&
        P.Part == sequencePart(inputType(Function, P.Param)))
      return Path{P.Param};
    return P;
  };
  for (const auto &[A, B] : Spec.Same) {
    Path Last = position(B);
    clause("same_sequence", position(A), &Last);
  }
  for (const auto &R : Spec.Infer->Requires) {
    if (!Text.empty())
      OS << ", ";
    OS << "survives(";
    path(R.Use);
    OS << ", " << effect(R.Kill) << '(';
    path(R.Kill);
    OS << "))";
  }
  for (const auto &P : Spec.Clears)
    clause("clears", P);
  for (const auto &Store : Spec.Stores)
    for (const auto &From : Store.Sources)
      clause("stores", Store.Target, &From);
  for (const auto &Flow : Spec.Infer->Flows) {
    if (!Text.empty())
      OS << ", ";
    OS << "storage(";
    path(Flow.Before);
    OS << " -> ";
    for (unsigned I = 0; I < Flow.After.size(); ++I) {
      if (I)
        OS << " | ";
      path(Flow.After[I]);
    }
    if (Flow.MayDie)
      OS << " | destroyed";
    OS << ')';
  }
  for (const auto &R : Spec.Infer->Reads) {
    if (!Text.empty())
      OS << ", ";
    OS << "reads(";
    read(R);
    OS << ')';
  }
  for (const auto &A : Spec.Infer->Anchors)
    clause("slot", A);
  // Print a complete identity mapping using the same generic shorthand
  // accepted on declarations. A cross-type projection still names its source.
  auto Whole = [&] {
    QualType T = outputType(Function);
    if (Spec.From.empty() || T->isReferenceType() || !handle(T))
      return false;
    unsigned I = Spec.From.front().Param;
    if (I >= Function->getNumParams() + hasReceiver(Function) ||
        !S.Context.hasSameUnqualifiedType(
            T, inputType(Function, I).getNonReferenceType()))
      return false;
    return Spec.From.size() == std::max<size_t>(1, dependencies(T).size()) &&
           llvm::all_of(Spec.From, [&](const Path &P) {
             return P.Param == I && P.Origin && P.Projections.empty() &&
                    !P.BoundAny &&
                    (P.Part == P.ResultPart || dependencies(T).size() == 1);
           });
  };
  if (Whole())
    clause("returns_from", Path{Spec.From.front().Param});
  else if (!Spec.From.empty()) {
    if (!Text.empty())
      OS << ", ";
    OS << "returns_from(";
    for (unsigned I = 0; I < Spec.From.size(); ++I) {
      if (I)
        OS << ", ";
      path(Spec.From[I]);
    }
    OS << ')';
  }
  S.Diag(Function->getLocation(), diag::remark_place_set_contract)
      << Function << (Text.empty() ? "none" : Text);
}

Value Checker::eval(const Expr *E, const Value *Init) {
  if (!E || Failed)
    return {};
  if (++Steps > 100000) {
    error(E->getExprLoc(), "analysis step limit exceeded");
    return {};
  }
  if (auto It = Operands.find(E); It != Operands.end()) {
    const Value &V = Slots.at(It->second);
    use(V, E->getExprLoc());
    return V;
  }
  if (auto *Default = dyn_cast<CXXDefaultArgExpr>(E))
    return eval(Default->getExpr());
  if (isa<StringLiteral>(E))
    return Value(Place{nullptr, E});
  if (isa<CXXThisExpr>(E)) {
    auto Self = Slots.find({});
    if (Self == Slots.end() || !Calls.empty())
      return unsupported(E);
    use(Self->second, E->getExprLoc());
    return Self->second;
  }
  if (auto *D = dyn_cast<DeclRefExpr>(E)) {
    Slot Key = slot(D);
    const auto *V = Key.first;
    if (!V || !V->hasLocalStorage()) {
      if (V && V->isUsableInConstantExpressions(S.Context)) {
        if (V->getType()->isIntegerType())
          return {};
        if (V->isConstexpr() && stateless(V->getType()))
          return Value(Place{V});
      }
      return unsupported(E);
    }
    if (auto I = Slots.find(Key); I != Slots.end()) {
      use(I->second, E->getExprLoc());
      return I->second;
    }
    if (handle(V->getType()) || V->getType()->isReferenceType())
      return unsupported(E);
    return Value(Place{V});
  }
  if (auto *M = dyn_cast<MemberExpr>(E)) {
    Slot Key = slot(M);
    if (Key.first && Slots.count(Key)) {
      use(Slots.at(Key), E->getExprLoc());
      return Slots.at(Key);
    }
    if (auto *V = dyn_cast<VarDecl>(M->getMemberDecl());
        V && V->isStaticDataMember() && V->getType()->isIntegerType() &&
        V->isUsableInConstantExpressions(S.Context)) {
      eval(M->getBase());
      return {};
    }
    auto *Field = dyn_cast<FieldDecl>(M->getMemberDecl());
    if (!Field ||
        (M->isArrow() && !elementPointer(M->getBase()->getType()) &&
         !isa<CXXThisExpr>(M->getBase()->IgnoreParenImpCasts())) ||
        Field->getType()->isReferenceType() || Field->getParent()->isUnion())
      return unsupported(E);
    const auto *Parent = cast<CXXRecordDecl>(Field->getParent());
    if (Parent->hasAttr<LifetimeDependsOnAttr>()) {
      auto *A = Field->getAttr<LifetimePointsIntoAttr>();
      QualType T = S.Context.getCanonicalTagType(Parent);
      if (A && handle(T) && Field->getType()->isPointerType() &&
          (supportedHandle(Field->getType()) ||
           region(Field->getType()->getPointeeType()))) {
        unsigned I = dependency(T, A->getRegion()->getName());
        Value Base;
        if (isa<CXXThisExpr>(M->getBase()->IgnoreParenImpCasts()) &&
            Calls.empty() && Slots.count({}))
          Base = Slots.at({});
        else
          Base = argument(M->getBase());
        if (I && Base.part(I)) {
          Value V = *Base.part(I);
          use(V, E->getExprLoc());
          return V;
        }
      }
      return unsupported(E);
    }
    // Select the handle of a returned product. As an object, the product is
    // still a temporary. A variable has a slot for its handle, checked above.
    if (Field == carriedHandle(M->getBase()->getType()))
      if (auto *Temp =
              dyn_cast<MaterializeTemporaryExpr>(M->getBase()->IgnoreParens()))
        if (isa<CallExpr>(Temp->getSubExpr()))
          return eval(Temp->getSubExpr());
    Value V = eval(M->getBase());
    if (Parent->hasAttr<LifetimeHandleAttr>()) {
      if (Field != handleField(Parent))
        return unsupported(E);
      return V;
    }
    // Fields of an anonymous struct are injected into the enclosing object.
    if (Field->isAnonymousStructOrUnion() && !Field->getType()->isUnionType())
      return V;
    if (auto *A = Field->getAttr<LifetimePointsIntoAttr>()) {
      if (Parent->isAnonymousStructOrUnion())
        Parent = dyn_cast<CXXRecordDecl>(Parent->getDeclContext());
      RegionPath Path =
          lookupRegion(Parent, regionName(A->getRegion()->getName()));
      auto *Owned = typedRegion(Path);
      QualType T = Field->getType();
      if (!Owned || !T->isPointerType() ||
          !S.Context.hasSameUnqualifiedType(T->getPointeeType(),
                                            Owned->getElement())) {
        error(E->getExprLoc(),
              "representation pointer does not match its owned region");
        return {};
      }
      return V.project(Path);
    }
    if (handle(Field->getType()))
      return unsupported(E);
    return V.project(Projection(Field));
  }
  if (auto *M = dyn_cast<MaterializeTemporaryExpr>(E)) {
    auto *Root = dyn_cast_or_null<VarDecl>(M->getExtendingDecl());
    Value Temp(Place{Root, M});
    CollectionRoot Key = Root ? CollectionRoot(Root) : CollectionRoot(M);
    if (region(M->getType()))
      trackContents(Key, M->getType());
    else if (M->getType()->isRecordType())
      trackRegions(Key, productRegions(M->getType()));
    Value V = eval(M->getSubExpr(), &Temp);
    if (handle(M->getType()) || V.Callback || V.Partial)
      return V;
    return Temp;
  }
  if (auto *C = dyn_cast<ExprWithCleanups>(E))
    return eval(C->getSubExpr(), Init);
  if (auto *B = dyn_cast<CXXBindTemporaryExpr>(E)) {
    // A lifetime-extended aggregate temporary can run an arbitrary destructor
    // without any constructor or explicit call appearing in its initializer.
    if (!canDestroy(B->getType()))
      return unsupported(E);
    return eval(B->getSubExpr(), Init);
  }
  if (auto *P = dyn_cast<ParenExpr>(E))
    return eval(P->getSubExpr(), Init);
  // Decay-copy in a range accessor can wrap either a prvalue of the same
  // type or a constructor call. Check that expression, not just the cast.
  if (auto *C = dyn_cast<ExplicitCastExpr>(E);
      C && isa<CXXStaticCastExpr, CXXFunctionalCastExpr>(C) &&
      (C->getCastKind() == CK_ConstructorConversion ||
       (C->getCastKind() == CK_NoOp && C->isPRValue() &&
        S.Context.hasSameUnqualifiedType(C->getType(),
                                         C->getSubExpr()->getType()))))
    return eval(C->getSubExpr(), Init);
  if (auto *C = dyn_cast<CXXStaticCastExpr>(E)) {
    if (C->getType()->isIntegerType() &&
        C->getSubExpr()->getType()->isIntegerType()) {
      eval(C->getSubExpr());
      return {};
    }
    return unsupported(E);
  }
  if (auto *C = dyn_cast<CStyleCastExpr>(E);
      C && C->getCastKind() == CK_ToVoid) {
    eval(C->getSubExpr());
    return {};
  }
  if (auto *C = dyn_cast<ImplicitCastExpr>(E)) {
    switch (C->getCastKind()) {
    case CK_NoOp:
    case CK_ConstructorConversion:
      return eval(C->getSubExpr(), Init);
    case CK_UserDefinedConversion:
      if (storedHandle(C->getType()) && isa<CXXMemberCallExpr>(C->getSubExpr()))
        return eval(C->getSubExpr());
      return unsupported(E);
    case CK_ArrayToPointerDecay:
      if (isa<StringLiteral>(C->getSubExpr()->IgnoreParens()))
        return eval(C->getSubExpr());
      return unsupported(E);
    case CK_LValueToRValue:
    case CK_IntegralCast:
    case CK_IntegralToBoolean:
      return eval(C->getSubExpr());
    default:
      return unsupported(E);
    }
  }
  if (auto *C = dyn_cast<CXXConstructExpr>(E)) {
    const auto *Ctor = C->getConstructor();
    // An empty braced list has no materialized backing array.
    if (C->isListInitialization() && C->getNumArgs() == 0 &&
        S.isStdInitializerList(C->getType(), nullptr))
      return Value(Place{nullptr, C});
    if (Ctor->isTrivial()) {
      if (Ctor->isCopyOrMoveConstructor() && C->getNumArgs() == 1 &&
          (handle(C->getType()) || Ctor->getParent()->isLambda())) {
        Value Copy = eval(C->getArg(0));
        Copy.Anchors.clear();
        return Copy;
      }
      if (Ctor->isCopyOrMoveConstructor() && C->getNumArgs() == 1 &&
          scalarRecord(C->getType())) {
        eval(C->getArg(0));
        return {};
      }
      if (!C->getNumArgs() && canDestroy(C->getType()))
        return {};
    }
    if (!handle(C->getType()) &&
        (!supportedElement(C->getType()) || !canDestroy(C->getType()))) {
      if (region(C->getType()))
        error(E->getExprLoc(), "owner destruction is not known to be confined "
                               "to its ownership tree");
      return unsupported(E);
    }
    unsigned Before = Mutations;
    SmallVector<Value, 4> Args;
    for (auto *A : C->arguments())
      Args.push_back(argument(A));
    if (Failed)
      return {};
    // A sole argument is complete before the constructor reads it. This
    // includes a backing array, which is built from left to right.
    if (Mutations != Before && C->getNumArgs() != 1)
      return unsupported(E);
    return apply(Ctor, Args, E->getExprLoc(), nullptr, Init);
  }
  if (auto *L = dyn_cast<CXXStdInitializerListExpr>(E)) {
    // The compiler has already performed all conversions into the const
    // backing array. Preserve each descriptor's target, not the array's
    // lifetime, until the destination copies its elements.
    auto *M = dyn_cast<MaterializeTemporaryExpr>(L->getSubExpr());
    if (!M || !storedHandle(S.Context.getBaseElementType(M->getType())))
      return eval(L->getSubExpr());
    auto *List = dyn_cast<InitListExpr>(M->getSubExpr());
    if (!List || List->hasArrayFiller())
      return unsupported(L);
    CollectionKey Key{M, Projection{}};
    Memory.Collections[Key] = Contents{false};
    for (const Expr *Element : List->inits()) {
      Value V = eval(Element);
      if (Failed || V.Sources.empty())
        return unsupported(Element);
      V.Anchors.clear();
      Memory.Collections.at(Key).add(V);
    }
    return Value(Place{nullptr, M});
  }
  if (auto *L = dyn_cast<InitListExpr>(E)) {
    // List-initialization through a conversion function can have an extra
    // semantic wrapper around the converted handle prvalue.
    if (storedHandle(L->getType()) && L->getNumInits() == 1 &&
        S.Context.hasSameType(L->getType(), L->getInit(0)->getType()))
      return eval(L->getInit(0));
    // A pointer initializer alone cannot establish ownership of its target.
    // Construct the representation through an audited primitive instead.
    if (auto *D = record(L->getType()); D && D->hasAttr<LifetimeOwnsAttr>())
      for (auto *F : D->fields())
        if (F->hasAttr<LifetimePointsIntoAttr>())
          return unsupported(L);
    for (auto *A : L->inits())
      eval(A);
    return {};
  }
  if (auto *C = dyn_cast<ConditionalOperator>(E)) {
    eval(C->getCond());
    unsigned Before = Mutations;
    Value Result = eval(C->getTrueExpr());
    Value Other = eval(C->getFalseExpr());
    if (Result.Callback || Other.Callback || Before != Mutations ||
        ((C->isGLValue() || handle(C->getType())) &&
         (Result.empty() || Other.empty())))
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
    if (llvm::all_of(L->captures(),
                     [](const auto &C) { return captureRoot(C); }))
      for (auto *Init : L->capture_inits())
        V.capture(eval(Init));
    return V;
  }
  if (auto *C = dyn_cast<CallExpr>(E))
    return call(C, nullptr, Init);
  if (auto *R = dyn_cast<CXXRewrittenBinaryOperator>(E))
    return eval(R->getSemanticForm());
  if (auto *B = dyn_cast<BinaryOperator>(E)) {
    if (B->getOpcode() == BO_Assign)
      return assign(B->getLHS(), B->getRHS());
    if (B->getOpcode() == BO_Comma) {
      eval(B->getLHS());
      return eval(B->getRHS());
    }
    if (B->isLogicalOp()) {
      eval(B->getLHS());
      State Skipped = Memory;
      eval(B->getRHS());
      join(Memory, Skipped);
      return {};
    }
    if (!B->isComparisonOp() && !B->isAdditiveOp() &&
        !B->isMultiplicativeOp() &&
        !(B->isCompoundAssignmentOp() && B->getType()->isIntegerType()))
      return unsupported(E);
    unsigned Before = Mutations;
    Value L = eval(B->getLHS());
    Value R = eval(B->getRHS());
    if (Mutations != Before || handle(B->getType()))
      return unsupported(E);
    if (handle(B->getLHS()->getType()) && !requireSame(L, R, E->getExprLoc()))
      error(E->getExprLoc(),
            "cannot prove positions belong to the same sequence");
    return {};
  }
  if (auto *U = dyn_cast<UnaryOperator>(E)) {
    if (U->getOpcode() == UO_AddrOf && handle(U->getSubExpr()->getType()))
      return unsupported(E);
    if (U->getOpcode() == UO_Minus || U->getOpcode() == UO_Plus) {
      eval(U->getSubExpr());
      return {};
    }
    if (U->getOpcode() == UO_LNot || U->getOpcode() == UO_Deref ||
        U->getOpcode() == UO_AddrOf || U->isIncrementDecrementOp())
      return eval(U->getSubExpr());
  }
  if (isa<IntegerLiteral, FloatingLiteral, CharacterLiteral, CXXBoolLiteralExpr,
          ImplicitValueInitExpr>(E))
    return {};
  return unsupported(E);
}

static const ParmVarDecl *forwardedParameter(const Expr *E);

Value Checker::call(const CallExpr *E, const Value *Replacement,
                    const Value *Init) {
  auto *F = E->getDirectCallee();
  // An explicit destructor call ends the receiver's lifetime, unlike an
  // ordinary method with an empty contract. Only model implicit cleanup.
  if (!F || isa<CXXDestructorDecl>(F))
    return unsupported(E);
  SourceLocation Loc = E->getExprLoc();
  auto *Op = dyn_cast<CXXOperatorCallExpr>(E);
  auto *Member = dyn_cast<CXXMemberCallExpr>(E);
  if (!Member && !Op &&
      !isa<DeclRefExpr>(E->getCallee()->IgnoreParenImpCasts()))
    return unsupported(E);
  // In assignment notation the entire braced RHS is sequenced before
  // the receiver, even if constructing the array invalidates storage.
  if (Op && Op->getOperator() == OO_Equal && Op->getNumArgs() == 2 &&
      S.getLangOpts().CPlusPlus17 && region(Op->getArg(0)->getType()) &&
      isa<CXXStdInitializerListExpr>(Op->getArg(1))) {
    Value RHS = eval(Op->getArg(1));
    Value LHS = eval(Op->getArg(0));
    if (Failed)
      return {};
    return apply(F, {LHS, RHS}, Loc, E, Init);
  }
  // Only trivial special members are transparent copies. In particular a
  // converting constructor or arbitrary operator= needs its own contract.
  if (!Replacement && Op && Op->getOperator() == OO_Equal &&
      Op->getNumArgs() == 2 && handle(Op->getArg(0)->getType())) {
    const auto *M = cast<CXXMethodDecl>(F);
    if (M->isTrivial() && M->isCopyOrMoveConstructorOrAssignment())
      return assign(Op->getArg(0), Op->getArg(1));
    // An output proxy can instead forward the assignment through its loan.
    auto I = Specs.find(M->getCanonicalDecl());
    if (I == Specs.end() || !I->second.Project ||
        !I->second.Project->ReturnsSelf)
      return unsupported(E);
  }

  // Do not assume an order among side-effecting arguments. Initially reject
  // nested writes/invalidations rather than evaluating just one permutation.
  // The object of a member access and the first operand of a subscript are
  // sequenced before the other arguments, so their effects are already over.
  // Nor does a sole argument have anything to conflict with.
  unsigned Before = Mutations;
  SmallVector<Value, 4> Args;
  if (Member) {
    Args.push_back(argument(Member->getImplicitObjectArgument()));
    if (S.getLangOpts().CPlusPlus17)
      Before = Mutations;
  }
  // Forwarders may adapt the receiver's value category.
  // The capture slots already describe that receiver; evaluate only the
  // actual invocation arguments, not the verified reference adapter again.
  bool Callback = Spec.Infer && Spec.Infer->Callable && Op &&
                  Op->getOperator() == OO_Call && Op->getNumArgs() &&
                  forwardedParameter(Op->getArg(0)) == Spec.Infer->Callable;
  const ParmVarDecl *Owner = nullptr;
  if (auto It = Specs.find(F->getCanonicalDecl());
      It != Specs.end() && It->second.Infer)
    Owner = It->second.Infer->OwnerParameter;
  bool Independent = Owner != nullptr;
  for (unsigned I = Callback; I < E->getNumArgs(); ++I) {
    const Expr *Arg = E->getArg(I);
    if (Owner && I == Owner->getFunctionScopeIndex()) {
      // Construct into a distinct call-site slot. A copy leaves the source
      // alone; a move redirects existing loans into this parameter.
      Value Site(Place{nullptr, Arg});
      eval(Arg, &Site);
      Args.push_back(Site);
    } else {
      Args.push_back(argument(Arg));
      if (!I && !Member &&
          (E->getNumArgs() == 1 || (Op && Op->getOperator() == OO_Subscript &&
                                    S.getLangOpts().CPlusPlus17)))
        Before = Mutations;
      if (Independent) {
        // A transfer may only be sequenced against independent scalar reads.
        const Expr *A = Arg->IgnoreParenImpCasts();
        if (auto *D = dyn_cast<DeclRefExpr>(A))
          Independent = D->getDecl()->getType()->isArithmeticType();
        else
          Independent = isa<IntegerLiteral, CXXBoolLiteralExpr,
                            CharacterLiteral, FloatingLiteral>(A);
      }
    }
  }
  if (Failed)
    return {};
  if (Before != Mutations && !Independent)
    return unsupported(E);
  if (Replacement)
    return replaceElement(E, Args, *Replacement);

  if (Callback) {
    auto *Body = dyn_cast_or_null<CompoundStmt>(F->getBody());
    if (!Body || !Calls.empty() || !hasReceiver(F) || F->isVariadic() ||
        Args.size() != F->getNumParams() ||
        (!F->getReturnType()->isVoidType() &&
         !F->getReturnType()->isArithmeticType()))
      return unsupported(E);
    for (unsigned I = 0; I < Args.size(); ++I) {
      auto *P = F->getParamDecl(I);
      if (!P->getType().getNonReferenceType()->isArithmeticType())
        return unsupported(E);
      if (P->getType()->isReferenceType()) {
        if (Args[I].Sources.empty())
          return unsupported(E);
        Slots[{P, nullptr}] = Args[I];
      }
    }
    if (!Body->body_empty())
      CallbackResult = dyn_cast<ReturnStmt>(Body->body_back());
    Calls.push_back(Loc);
    statement(Body);
    Calls.pop_back();
    CallbackResult = nullptr;
    for (auto *P : F->parameters()) {
      Slots.erase({P, nullptr});
      expire(P, Loc);
    }
    return {};
  }
  if (Spec.Invoke && Op && Op->getOperator() == OO_Call && !Args.empty() &&
      slot(Op->getArg(0)).first ==
          Function->getParamDecl(Spec.Invoke->first.Param)) {
    // Check the algorithm without replaying the closure. The only incoming
    // loans known to survive are those in the protected sequence.
    Value Protected = bind(Spec.Invoke->second, Inputs);
    Memory.forEachLoan([&](Value &Loan) {
      if (llvm::any_of(Loan.Sources, [](Place P) { return P.external(); }) &&
          !same(Loan, Protected))
        Loan.Dead = Loc;
    });
    ++Mutations;
    return {};
  }
  if (Op && Op->getOperator() == OO_Call && !Args.empty() &&
      Args.front().Callback && Args.front().Callback->getCallOperator() == F) {
    contextual(F, E, ArrayRef<Value>(Args).drop_front(), &Args.front());
    return {};
  }
  auto *Pattern = F->getTemplateInstantiationPattern();
  auto I = Specs.find(Pattern ? Pattern : F);
  if (I != Specs.end() && I->second.Contextual) {
    contextual(F, E, Args);
    return {};
  }
  return apply(F, Args, Loc, E, Init);
}

// Direct reference binding and arithmetic value conversions have no hidden
// calls. Converting constructors and by-value class copies need more effects.
static bool directArgument(ASTContext &Ctx, QualType From, QualType To) {
  if (From->isArrayType() && To->isPointerType())
    return Ctx.hasSameType(Ctx.getArrayDecayedType(From), To);
  return (To->isArithmeticType() && From->isArithmeticType()) ||
         (To->isReferenceType() &&
          Ctx.hasSameUnqualifiedType(From, To.getNonReferenceType()));
}

// Only member candidates participate in class assignment. Ask Sema for the
// selected overload without synthesizing or evaluating an assignment body.
static const CXXMethodDecl *selectAssignment(Sema &S, QualType T, QualType Ref,
                                             SourceLocation Loc) {
  EnterExpressionEvaluationContext Unevaluated(
      S, Sema::ExpressionEvaluationContext::Unevaluated);
  OpaqueValueExpr LHS(Loc, T, VK_LValue);
  OpaqueValueExpr RHS(Loc, Ref.getNonReferenceType(),
                      Expr::getValueKindForType(Ref));
  Expr *Args[] = {&LHS, &RHS};
  OverloadCandidateSet Candidates(Loc, OverloadCandidateSet::CSK_Operator);
  S.AddMemberOperatorCandidates(OO_Equal, Loc, Args, Candidates);
  OverloadCandidateSet::iterator Best;
  if (Candidates.BestViableFunction(S, Loc, Best) != OR_Success)
    return nullptr;
  auto *M = dyn_cast_or_null<CXXMethodDecl>(Best->Function);
  if (!M || !hasReceiver(M) || M->isVirtual() || M->isVariadic() ||
      M->getParent() != record(T) || M->getNumParams() != 1 ||
      !directArgument(S.Context, RHS.getType(),
                      M->getParamDecl(0)->getType()) ||
      M->getReturnType()->isRecordType())
    return nullptr;
  return M;
}

// Model T(std::forward<Args>(args)...) without evaluating or instantiating a
// second constructor body. The wrapper's substituted reference types preserve
// cv-qualification and value category, unlike the original call expressions.
static const CXXConstructorDecl *
selectConstructor(Sema &S, QualType T, ArrayRef<QualType> Refs,
                  SourceLocation Loc,
                  const CXXConversionDecl **Conversion = nullptr) {
  SmallVector<Expr *, 4> Args;
  for (QualType Ref : Refs) {
    Args.push_back(new (S.Context) OpaqueValueExpr(
        Loc, Ref.getNonReferenceType(), Expr::getValueKindForType(Ref)));
  }
  EnterExpressionEvaluationContext Unevaluated(
      S, Sema::ExpressionEvaluationContext::Unevaluated);
  auto Entity = InitializedEntity::InitializeTemporary(T);
  auto Kind = Args.empty() ? InitializationKind::CreateValue(Loc, Loc, Loc)
                           : InitializationKind::CreateDirect(Loc, Loc, Loc);
  InitializationSequence Seq(S, Entity, Kind, Args);
  if (Seq.getKind() != InitializationSequence::NormalSequence)
    return nullptr;
  if (Conversion && Args.size() == 1 && llvm::hasSingleElement(Seq.steps()) &&
      Seq.step_begin()->Kind == InitializationSequence::SK_UserConversion) {
    auto *Op = dyn_cast<CXXConversionDecl>(Seq.step_begin()->Function.Function);
    if (Op && hasReceiver(Op) && !Op->isVirtual() && !Op->getNumParams() &&
        Op->getParent() == record(Refs.front()) &&
        S.Context.hasSameType(Op->getReturnType(), T))
      *Conversion = Op;
    return nullptr;
  }
  const CXXConstructorDecl *Ctor = nullptr;
  for (const auto &Step : Seq.steps()) {
    if (Step.Kind == InitializationSequence::SK_ZeroInitialization)
      continue;
    if (Ctor ||
        Step.Kind != InitializationSequence::SK_ConstructorInitialization)
      return nullptr;
    Ctor = cast<CXXConstructorDecl>(Step.Function.Function);
  }
  if (!Ctor || Ctor->isDeleted() || Ctor->isVariadic() ||
      Ctor->getNumParams() != Args.size())
    return nullptr;
  for (unsigned I = 0; I < Args.size(); ++I)
    if (!directArgument(S.Context, Args[I]->getType(),
                        Ctor->getParamDecl(I)->getType()))
      return nullptr;
  return Ctor;
}

void Checker::construct(ArrayRef<Projection> Where, QualType T,
                        const Value *Base, ArrayRef<QualType> Refs,
                        ArrayRef<Value> Forwarded, SourceLocation Loc) {
  for (unsigned I = 0; I < Forwarded.size(); ++I) {
    QualType Arg = Refs[I].getNonReferenceType();
    const auto &Sources = Forwarded[I].Sources;
    bool Literal = Arg->isArrayType() && Sources.size() == 1 &&
                   isa_and_nonnull<StringLiteral>(Sources.front().Temporary);
    if (Sources.empty() ||
        (!supportedElement(Arg) && !storedHandle(Arg) && !Literal)) {
      error(Loc, "unsupported forwarded construction argument");
      return;
    }
    if (T->isArithmeticType() &&
        (!Arg->isArithmeticType() || Forwarded.size() > 1)) {
      error(Loc, "unsupported scalar construction");
      return;
    }
  }
  if (T->isArithmeticType())
    return;
  auto *Ctor = selectConstructor(S, T, Refs, Loc);
  if (!Ctor) {
    error(Loc, "unsupported delegated construction or argument conversion");
    return;
  }
  Value Site;
  if (Base)
    Site = Base->project(Where);
  delegate(Ctor, Base ? &Site : nullptr, Forwarded, Loc);
}

Value Checker::delegate(const CXXMethodDecl *Method, const Value *Site,
                        ArrayRef<Value> Args, SourceLocation Loc) {
  if (Method->isTrivial() &&
      scalarRecord(Method->getFunctionObjectParameterType()))
    return {};
  if (Delegates.size() >= 32 || llvm::is_contained(Delegates, Method)) {
    error(Loc, isa<CXXConstructorDecl>(Method)
                   ? "recursive delegated construction"
                   : "recursive delegated assignment");
    return {};
  }
  const Value *Previous = Destination;
  Destination = Site;
  Delegates.push_back(Method);
  Value Result = apply(Method, Args, Loc);
  Delegates.pop_back();
  Destination = Previous;
  return Result;
}

bool trustedContract(const FunctionDecl *F, Contract &C);

// A collection of owners conflates indices. We cannot rename one arbitrary
// element's allocation on behalf of all the others. Instead, prove that the
// actual constructor preserves the same region for *each* old element.
static bool transfersStorage(const CXXConstructorDecl *Ctor,
                             const Contract &C) {
  if (!Ctor->isMoveConstructor() || !C.Storage ||
      C.Storage->Source.Projections != C.Storage->Target.Projections)
    return false;
  const auto *D = Ctor->getParent();
  auto *Moved = typedRegion(C.Storage->Source.Projections);
  for (auto *A : D->specific_attrs<LifetimeOwnsAttr>())
    if (A != Moved)
      return false;
  // Shallow invalidation spares *all* separately allocated descendants.
  // A transfer of just one region says nothing about sibling subowners,
  // including ones hidden behind ordinary aggregate fields.
  if (D->hasAttr<LifetimeRegionAliasAttr>() || D->hasAttr<LifetimeRegionAttr>())
    return false;
  SmallVector<const CXXRecordDecl *, 4> Work{D};
  llvm::SmallPtrSet<const CXXRecordDecl *, 8> Seen;
  while (!Work.empty()) {
    auto *Parent = Work.pop_back_val();
    if (!Seen.insert(Parent).second)
      continue;
    auto enqueue = [&](QualType T) {
      T = D->getASTContext().getBaseElementType(T);
      if (!T->isRecordType())
        return true;
      auto *Child = record(T);
      if (!Child || region(T))
        return false;
      Work.push_back(Child);
      return true;
    };
    for (const auto &Base : Parent->bases())
      if (!enqueue(Base.getType()))
        return false;
    for (const auto *Field : Parent->fields())
      if (!enqueue(Field->getType()))
        return false;
  }
  return true;
}

void Checker::trackContents(CollectionRoot Root, QualType T,
                            std::optional<unsigned> Input) {
  auto *D = record(T);
  if (!D)
    return;
  if (Input && invariant(D)) {
    auto Link = resolveInvariant(T);
    if (!Link || !Spec.Infer) {
      error(Function->getLocation(),
            "storage invariants require a checked definition");
      return;
    }
    trackRegions(Root, {Link->Target}, Input);
    auto &Sink = Sinks.back();
    Sink.RequiredSource = Path{*Input, false, Link->Source};
    // Constructors establish the relationship from scratch. Otherwise
    // assume it at entry only because every caller must prove it.
    if (!(*Input == 0 && isa<CXXConstructorDecl>(Function))) {
      Spec.Infer->Invariants.emplace_back(Sink.Target, *Sink.RequiredSource);
      auto &Data = Memory.Collections.at(Sink.Key);
      Data.UnknownPrefix = false;
      Data.add(bind(*Sink.RequiredSource, Inputs));
      Data.Entry = Contents::Unchanged;
    }
    return;
  }
  for (auto *A : D->specific_attrs<LifetimeOwnsAttr>())
    trackRegions(Root, {RegionPath{A}}, Input);
}

void Checker::trackRegions(CollectionRoot Root, ArrayRef<RegionPath> Paths,
                           std::optional<unsigned> Input) {
  for (const auto &R : Paths) {
    if (!storedHandle(typedRegion(R)->getElement()))
      continue;
    CollectionKey Key{Root, R.front()};
    Memory.Collections.try_emplace(Key);
    if (Input)
      Sinks.push_back({Key, Path{*Input, false, R}});
  }
}

void Checker::checkInvariant(const Value &Storage, const Value &Source,
                             SourceLocation Loc) {
  auto *Data = contents(Storage, Loc);
  if (!Data)
    return;
  if (Data->UnknownPrefix || Source.Sources.size() != 1) {
    error(Loc, "cannot establish storage invariant");
    return;
  }
  if (!Data->Payload.Sources.empty() || Data->Payload.Dead.isValid()) {
    const Value &Item = Data->Payload;
    if (Item.Dead.isValid() || Item.Sources != Source.Sources ||
        !Item.Anchors.empty() || Item.Pinned) {
      error(Loc, "stored dependency violates the storage invariant");
      if (Item.Dead.isValid())
        S.Diag(Item.Dead, diag::note_place_set)
            << "dependency invalidated here";
      return;
    }
    use(Item, Loc);
  }
}

// Only dependencies still present on a normal exit escape. A may-store
// accumulates across exits, whereas forgetting the entry contents requires
// a proven clear on every exit.
void Checker::checkStores(SourceLocation Loc, bool Returning) {
  for (auto &Sink : Sinks) {
    if (Sink.Target.Param == Path::Result && !Returning)
      continue;
    const auto &Data = Memory.Collections.at(Sink.Key);
    if (Sink.RequiredSource) {
      checkInvariant(bind(Sink.Target, Inputs),
                     bind(*Sink.RequiredSource, Inputs), Loc);
      if (Failed)
        return;
    }
    if (Sink.Target.Param == Path::Result && Data.UnknownPrefix) {
      error(Loc, "unknown element dependencies in returned owner");
      return;
    }
    if (Data.UnknownPrefix && llvm::is_contained(Spec.Clears, Sink.Target)) {
      error(Loc, "entry contents may survive the declared clear");
      return;
    }
    if (!Data.Payload.Sources.empty() || Data.Payload.Dead.isValid()) {
      const Value &Item = Data.Payload;
      if (Item.Pinned) {
        error(Loc, "cannot store a parent-dependent handle across calls");
        return;
      }
      for (const Place &P : Item.Sources) {
        if (Sink.Target.Param == Path::Result && P.sameRoot(Place{}) &&
            !P.Any && llvm::is_contained(Spec.Infer->ResultRegions, P.Path))
          continue;
        if (!P.external() && !isa_and_nonnull<StringLiteral>(P.Temporary)) {
          error(Loc, "stored dependency escapes its source");
          return;
        }
        if (!Spec.Infer && !llvm::any_of(Spec.Stores, [&](const auto &Entry) {
              return Entry.Target == Sink.Target && covered(P, Entry.Sources);
            })) {
          error(Loc, "stored dependency is not covered by 'stores'");
          return;
        }
      }
      use(Item, Loc);
    }
    if (Sink.Exits)
      Sink.Exits->merge(Data);
    else
      Sink.Exits = Data;
  }
}

void Checker::finishStores(SourceLocation Loc) {
  for (const auto &Sink : Sinks) {
    if (!Sink.Exits || Sink.Exits->Entry == Contents::Unchanged)
      continue;
    const Contents &Data = *Sink.Exits;
    if (!Data.UnknownPrefix && Data.Entry == Contents::None &&
        Sink.Target.Param != Path::Result)
      Spec.Clears.push_back(Sink.Target);
    if (!Data.Payload.Sources.empty()) {
      Contract::Store Effect{Sink.Target, {}};
      for (const auto &P : Data.Payload.Sources) {
        if (P.sameRoot(Place{}))
          Effect.Sources.push_back({Path::Result, false, P.Path});
        else
          Effect.Sources.push_back(inputPath(P, Loc));
      }
      Spec.Stores.push_back(std::move(Effect));
    }
  }
}

// The content slot participates in ordinary lifetime checking, including
// source invalidations, moves, scope exits and joins. Relocating the outer
// allocation doesn't change these loans.
Contents *Checker::contents(const Value &Storage, SourceLocation Loc) {
  if (Storage.Sources.size() == 1) {
    const Place &P = Storage.Sources.front();
    if (!P.Any && typedRegion(P.Path) &&
        (P.Path.size() == 1 ||
         (P.Path.size() == 2 && isa<const FieldDecl *>(P.Path.front())))) {
      CollectionRoot Root = P.Root || !P.Temporary
                                ? CollectionRoot(P.Root)
                                : CollectionRoot(P.Temporary);
      auto It = Memory.Collections.find({Root, P.Path.front()});
      if (It != Memory.Collections.end())
        return &It->second;
    }
  }
  error(Loc, "untracked storage for handles");
  return nullptr;
}

// Resolve the payload, not the address of the descriptor. A visible helper
// reading an untouched input can defer this lookup to each of its callers.
Value Checker::readStored(const Value &Storage, bool All, SourceLocation Loc) {
  auto *Data = contents(Storage, Loc);
  if (!Data)
    return {};
  Value Loan;
  if (!Data->UnknownPrefix) {
    Loan = Data->Payload;
  } else {
    const Place &P = Storage.Sources.front();
    if (!Spec.Infer || !P.external() || !Data->Payload.Sources.empty()) {
      error(Loc, "cannot read unknown incoming element dependencies");
      return {};
    }
    Path Collection = inputPath(P, Loc);
    auto &Reads = Spec.Infer->Reads;
    unsigned I = 0;
    while (I < Reads.size() &&
           !(Reads[I].Collection == Collection && Reads[I].All == All))
      ++I;
    Place Payload;
    Payload.Incoming = true;
    Payload.StoredInput = I + 1;
    Payload.Any = true;
    if (I == Reads.size()) {
      Reads.push_back({Collection, All});
      Inputs.emplace_back(Payload);
    }
    for (const auto &K : Data->PriorKills) {
      auto Dead = bind(K, Inputs);
      protect(Dead.Sources.front(), Storage, K.Destroys, Loc,
              "handle storage may have changed before the read");
      requireSurvival(Dead.Sources.front(), K.Destroys, Payload, Loc, Loc,
                      false);
    }
    Loan = Value(Payload);
  }
  if (Loan.Sources.empty())
    error(Loc, "cannot establish stored dependency");
  use(Loan, Loc);
  return Loan;
}

Value Checker::makeHandle(QualType T, const Value *Site,
                          ArrayRef<QualType> Refs, ArrayRef<Value> Args,
                          SourceLocation Loc) {
  const CXXConversionDecl *Conversion = nullptr;
  // Initialization from a prvalue of the same type calls no constructor.
  bool Elided = Refs.size() == 1 && !Refs.front()->isReferenceType() &&
                S.Context.hasSameUnqualifiedType(T, Refs.front());
  auto *Ctor =
      Elided ? nullptr : selectConstructor(S, T, Refs, Loc, &Conversion);
  if (Elided ||
      (Ctor && Ctor->isCopyOrMoveConstructor() && Ctor->isTrivial())) {
    Value Copy = Args.front();
    Copy.Anchors.clear();
    return Copy;
  }
  auto *Op = Ctor ? static_cast<const CXXMethodDecl *>(Ctor) : Conversion;
  if (!Op) {
    error(Loc, "unsupported handle construction");
    return {};
  }
  return delegate(Op, Site, Args, Loc);
}

// Use the same constructor and destination semantics as a local declaration.
// In particular, check the selected move even when NRVO is possible.
void Checker::checkOwnerResult(const Expr *E, SourceLocation Loc) {
  const Expr *R = E->IgnoreParens();
  if (auto *Clean = dyn_cast<ExprWithCleanups>(R))
    R = Clean->getSubExpr();
  if (auto *Temp = dyn_cast<CXXBindTemporaryExpr>(R))
    R = Temp->getSubExpr();
  Value Result(Place{});
  if (!region(Function->getReturnType())) {
    if (!supportedObject(Function->getReturnType())) {
      unsupported(E);
      return;
    }
    // Analyze the actual non-elided construction. NRVO is not an
    // alternative proof of safety for views of the local's inline storage.
    initProduct(Result, R);
    return;
  }
  if (!R->isPRValue() ||
      !isa<CXXConstructExpr, CallExpr, ExplicitCastExpr>(R)) {
    error(Loc, "unsupported owner return expression");
    return;
  }
  eval(E, &Result);
}

// A copy reads the entry payloads, not the source's slots on return.
// Keep the symbolic loan in the usual dataflow so subsequent invalidations
// and escape checks still apply before the caller supplies the actual entries.
Contents Checker::snapshot(const Value &Storage, const Contents &Data,
                           SourceLocation Loc) {
  if (Data.UnknownPrefix) {
    Contents Result{false};
    Result.add(readStored(Storage, true, Loc));
    return Result;
  }
  if (!Data.Payload.Sources.empty() || Data.Payload.Dead.isValid())
    use(Data.Payload, Loc);
  Contents Result = Data;
  Result.Entry = Contents::None;
  return Result;
}

void Checker::copyElements(const Contract::Copy &Copy, const FunctionDecl *F,
                           ArrayRef<Value> Args, const Value *Init,
                           SourceLocation Loc) {
  QualType T = Copy.Region->getElement();
  Projection Region(Copy.Region);
  Value Source = Args[Copy.Param];
  if (Copy.From == Copy.Range)
    return copyRange(Copy, F, Source, Init, Loc);
  bool Empty = false;
  if (Copy.From == Copy.List) {
    QualType Element;
    const Expr *Array =
        Source.Sources.size() == 1 ? Source.Sources.front().Temporary : nullptr;
    Empty = isa_and_nonnull<CXXConstructExpr>(Array);
    if (!S.isStdInitializerList(F->getParamDecl(0)->getType(), &Element) ||
        !S.Context.hasSameType(T, Element) ||
        (!Empty && !isa_and_nonnull<MaterializeTemporaryExpr>(Array))) {
      error(Loc, "expected an initializer list of the element type");
      return;
    }
  } else {
    Source = Source.project(Region);
  }
  bool Assign = !isa<CXXConstructorDecl>(F);
  const Value *Base = Assign ? &Args.front() : Init;
  Value Target = Base ? Base->project(Region) : Value();
  if (Assign) {
    // The audited operator skips self-assignment. Matching may-sets alone
    // cannot prove this, e.g. for two elements of a nested collection.
    if (Copy.From != Copy.List && Target.hasUniquePath() &&
        Target.Sources == Source.Sources)
      return;
    if (Target.Sources.empty()) {
      error(Loc, "unknown copy assignment destination");
      return;
    }
    Path Replaced{0, false, {Region}, true};
    kill(Target, Replaced, Loc, {});
    if (Failed)
      return;
  }
  if (Empty) {
    if (storedHandle(T))
      if (auto *To = contents(Target, Loc))
        *To = Contents{false};
    return;
  }
  if (T->isArithmeticType())
    return;
  // A list has const elements. An implementation copying a const owner can
  // still read them through a pointer to mutable T, so require every such
  // expression to select the same operation instead of guessing which it is.
  QualType Ref = S.Context.getLValueReferenceType(T.withConst());
  auto select = [&](auto Select) {
    auto *Op = Select(Ref);
    if (Op && Copy.From != Copy.List &&
        Select(S.Context.getLValueReferenceType(T)) != Op)
      error(Loc, "element copy depends on whether its source is const");
    return Op;
  };
  // Capacity reuse can assign a prefix and construct a suffix. A full
  // replacement is covered by zero assignments and repeated construction.
  if (Assign) {
    auto *Method = select([&](QualType From) {
      return T->isRecordType() ? selectAssignment(S, T, From, Loc) : nullptr;
    });
    if (Failed)
      return;
    if (!Method || (storedHandle(T) && (!Method->isTrivial() ||
                                        !Method->isCopyAssignmentOperator()))) {
      error(Loc, "cannot verify element copy assignment");
      return;
    }
    if (!storedHandle(T))
      repeat(Loc, [&] { delegate(Method, &Target, {Target, Source}, Loc); });
    if (Failed)
      return;
  }
  auto *Ctor =
      select([&](QualType From) { return selectConstructor(S, T, From, Loc); });
  if (Failed)
    return;
  if (!storedHandle(T)) {
    repeat(Loc, [&] { construct(Region, T, Base, Ref, Source, Loc); });
    return;
  }
  if (!Ctor || !Ctor->isCopyConstructor() || !Ctor->isTrivial()) {
    error(Loc, "cannot verify handle copy construction");
    return;
  }
  Contents *From = nullptr;
  if (Copy.From == Copy.List) {
    auto I = Memory.Collections.find(
        {Source.Sources.front().Temporary, Projection{}});
    if (I != Memory.Collections.end())
      From = &I->second;
  } else {
    From = contents(Source, Loc);
  }
  auto *To = Base ? contents(Target, Loc) : nullptr;
  if (!From || !To) {
    error(Loc, "cannot establish element copy endpoints");
    return;
  }
  *To = snapshot(Source, *From, Loc);
}

// Resolve *range.begin() by the rules of a range-based for statement. Its
// type and value category belong to the iterator, not to the contract.
static Expr *rangeElement(Sema &S, Expr *Range, SourceLocation Loc) {
  EnterExpressionEvaluationContext Unevaluated(
      S, Sema::ExpressionEvaluationContext::Unevaluated);
  DeclarationNameInfo Name(&S.Context.Idents.get("begin"), Loc);
  LookupResult Members(S, Name, Sema::LookupMemberName);
  Members.suppressDiagnostics();
  if (auto *D = record(Range->getType()))
    S.LookupQualifiedName(Members, const_cast<CXXRecordDecl *>(D));
  OverloadCandidateSet Candidates(Loc, OverloadCandidateSet::CSK_Normal);
  ExprResult Begin;
  if (S.BuildForRangeBeginEndCall(Loc, Loc, Name, Members, &Candidates, Range,
                                  &Begin) != Sema::FRS_Success)
    return nullptr;
  auto Element = S.BuildUnaryOp(nullptr, Loc, UO_Deref, Begin.get());
  return Element.isUsable() ? Element.get() : nullptr;
}

// copies(this.region, range) promises T(*it) for each element, in order, with otherwise
// lifetime-neutral iteration. As with writes(out, in), it does *not* promise
// that either half is harmless. Check the read and the construction it feeds
// zero or more times. A temporary element dies before the next one is read.
void Checker::copyRange(const Contract::Copy &Copy, const FunctionDecl *F,
                        const Value &Range, const Value *Base,
                        SourceLocation Loc) {
  QualType T = Copy.Region->getElement();
  Value Target = Base ? Base->project(Projection(Copy.Region)) : Value();
  auto *Param = F->getParamDecl(Copy.Param - hasReceiver(F));
  QualType Type = Param->getType().getNonReferenceType();
  Slot Position{Param, nullptr};
  if (Range.empty() || Slots.count(Position)) {
    error(Loc, "unknown or recursive range construction");
    return;
  }
  auto *Operand = new (S.Context) OpaqueValueExpr(Loc, Type, VK_LValue);
  const Expr *Read = rangeElement(S, Operand, Loc);
  if (!Read) {
    error(Loc, "cannot resolve the range's elements");
    return;
  }
  QualType From = Read->getType();
  bool Fresh = Read->isPRValue();
  QualType Ref = Read->isLValue() ? S.Context.getLValueReferenceType(From)
                                  : S.Context.getRValueReferenceType(From);
  // An owner lends the elements in its region. A handle says what it reads
  // through the contracts of begin() and the iterator's operator*.
  const LifetimeOwnsAttr *Owned = nullptr;
  if (region(Type)) {
    Owned = singleRegion(record(Type));
    if (!Owned || Fresh ||
        !S.Context.hasSameUnqualifiedType(From, Owned->getElement())) {
      error(Loc, "range does not yield the elements that it owns");
      return;
    }
  }
  Slots[Position] = Owned ? Range.project(Projection(Owned)) : Range;
  Operands[Operand] = Position;
  llvm::scope_exit Finish([&] {
    Operands.erase(Operand);
    Slots.erase(Position);
  });
  if (storedHandle(T)) {
    auto *To = Base ? contents(Target, Loc) : nullptr;
    if (!To) {
      error(Loc, "cannot establish element copy endpoints");
      return;
    }
    *To = Contents{false};
    // Copying descriptors in order preserves what we know about each one.
    if (Owned && S.Context.hasSameUnqualifiedType(From, T)) {
      auto *Ctor = selectConstructor(S, T, Ref, Loc);
      auto *Data = contents(Slots.at(Position), Loc);
      if (!Data)
        return;
      if (!Ctor || !Ctor->isCopyConstructor() || !Ctor->isTrivial())
        error(Loc, "cannot verify handle copy construction");
      else
        *To = snapshot(Slots.at(Position), *Data, Loc);
      return;
    }
  }
  if (Owned && storedHandle(From)) {
    auto *Data = contents(Slots.at(Position), Loc);
    if (!Data || (!Data->UnknownPrefix && Data->Payload.Sources.empty()))
      return; // An empty source constructs nothing.
  }
  Value Site(Place{nullptr, Read});
  // An element stored inside the iterator lasts no longer than a temporary.
  Place Iterator;
  if (auto *Call = dyn_cast<CXXOperatorCallExpr>(Read->IgnoreImplicit())) {
    const Expr *E = Call->getArg(0)->IgnoreParens();
    while (auto *C = dyn_cast<ImplicitCastExpr>(E))
      E = C->getSubExpr()->IgnoreParens();
    Iterator.Temporary = E;
  }
  llvm::SaveAndRestore Current(Consumed, Fresh ? Read : nullptr);
  repeat(Loc, [&] {
    unsigned Before = Mutations;
    Value Element = Slots.at(Position);
    if (!Owned)
      Element = eval(Read, &Site);
    else if (storedHandle(From))
      Element = readStored(Element, false, Loc);
    if (Failed)
      return;
    if (Before != Mutations) {
      error(Loc, "reading a range element must be lifetime-neutral");
      return;
    }
    if (Fresh) {
      if (handle(From))
        Element.Object = Site.Sources.front();
      else
        Element = Site;
    }
    if (storedHandle(T)) {
      Value Item = makeHandle(T, &Target, Ref, Element, Loc);
      if (!Failed && Item.Sources.empty())
        error(Loc, "cannot establish stored dependency");
      if (Failed)
        return;
      if (llvm::any_of(Item.Sources, [&](const Place &P) {
            return Iterator.Temporary && P.sameRoot(Iterator);
          })) {
        error(Loc, "stored dependency refers to the range's iterator");
        return;
      }
      if (llvm::any_of(Item.Sources, [&](const Place &P) {
            return P.sameRoot(Site.Sources.front());
          })) {
        error(Loc, "stored dependency refers to a temporary element of the "
                   "range");
        S.Diag(Range.Callback ? Range.Callback->getBeginLoc() : Loc,
               diag::note_place_set)
            << ("each '" +
                From.getCanonicalType().getUnqualifiedType().getAsString(
                    S.Context.getPrintingPolicy()) +
                "' is destroyed before the next is read");
        return;
      }
      if (auto *To = contents(Target, Loc))
        To->add(Item);
    } else if (!T->isArithmeticType() || !From->isArithmeticType())
      construct(Projection(Copy.Region), T, Base, Ref, Element, Loc);
    // The iterator is still needed to advance.
    if (!Failed)
      use(Slots.at(Position), Loc);
  });
}

// The library selects the reference used for each old element (for example,
// const T& rather than T&& when a move might throw). Only instantiate the
// selector on growth: an observer can work with an incomplete element type.
void Checker::relocate(const Contract &C, const Value &Base,
                       SourceLocation Loc) {
  QualType T = C.Relocated->getElement();
  if (!canDestroy(T)) {
    error(Loc, "element destruction is not known to be confined to its "
               "ownership tree");
    return;
  }
  TemplateArgumentListInfo Args(Loc, Loc);
  Args.addArgument(TemplateArgumentLoc(
      TemplateArgument(T), S.Context.getTrivialTypeSourceInfo(T, Loc)));
  QualType Ref = S.CheckTemplateIdType(ElaboratedTypeKeyword::None,
                                       TemplateName(C.RelocationSource), Loc,
                                       Args, nullptr, false);
  if (Ref.isNull() || !Ref->isReferenceType() ||
      !S.Context.hasSameUnqualifiedType(Ref.getNonReferenceType(), T)) {
    error(Loc, "expected a relocation source reference to the element type");
    return;
  }
  Value Elements = Base.project(Projection(C.Relocated));
  Path Retirement{0, false, {C.Relocated}};
  if (storedHandle(T)) {
    auto *Ctor = selectConstructor(S, T, Ref, Loc);
    if (!Ctor || !Ctor->isCopyOrMoveConstructor() || !Ctor->isTrivial())
      error(Loc, "cannot verify handle relocation");
  } else if (region(T)) {
    const auto *Ctor = selectConstructor(S, T, Ref, Loc);
    Contract Move;
    if (!Ctor || !Ctor->isCopyOrMoveConstructor() ||
        !trustedContract(Ctor, Move) || Move.Construct ||
        !Move.Separate.empty() || !Move.Same.empty()) {
      error(Loc, "cannot verify owner relocation");
    } else {
      // With a single source argument, any declared kills are already
      // covered by deep retirement. A transfer proof permits a shallow one.
      Retirement.Destroys = !transfersStorage(Ctor, Move);
    }
  } else {
    construct(Projection(C.Relocated), T, &Base, Ref, Elements, Loc);
  }
  if (Failed) {
    S.Diag(Loc, diag::note_place_set)
        << ("while checking relocation from '" +
            Ref.getCanonicalType().getAsString(S.Context.getPrintingPolicy()) +
            "'");
    return;
  }
  kill(Elements, Retirement, Loc, {});
}

// Bind a trusted template's contract on the selected specialization. Use the
// parameter names on the annotated declaration, not an out-of-line definition.
bool trustedContract(const FunctionDecl *F, Contract &C) {
  if (isa<CXXDestructorDecl>(F) || F->isVariadic() || !available(F))
    return false;
  const FunctionDecl *Source = contractSource(F);
  if (!Source || !C.parse(F, Source) || !C.Trusted)
    return false;
  if (C.Construct) {
    // A reference result names the new object. A handle can name its position.
    QualType Out = outputType(F);
    if (!C.From.empty() && (Out->isReferenceType() || !handle(Out)) &&
        (C.From.size() != 1 ||
         C.From.front().Projections != C.Construct->Where ||
         !F->getReturnType()->isLValueReferenceType() ||
         !F->getASTContext().hasSameType(
             C.Construct->Type, F->getReturnType().getNonReferenceType())))
      return false;
  }
  if (const auto *Ctor = dyn_cast<CXXConstructorDecl>(F))
    return handle(Ctor->getFunctionObjectParameterType()) == !C.From.empty();
  QualType T = outputType(F);
  if (hasReceiver(F)) {
    QualType Self = cast<CXXMethodDecl>(F)->getFunctionObjectParameterType();
    if (C.Adapt == Contract::Partial)
      return stateless(Self) && record(T) && record(T)->hasTrivialDestructor();
    if (C.Adapt == Contract::Yield)
      return handle(Self) &&
             (handle(T) || supportedElement(T.getNonReferenceType()));
    if (!handle(Self) && !region(Self) && !stateless(Self))
      return false;
    if (C.namesHandleSlot(F))
      return C.returnsSelf(F);
  }
  if (C.Adapt == Contract::Compose)
    return true;
  if (T->isReferenceType() && handle(T)) {
    if (!storedHandle(T) || C.From.size() != 1)
      return false;
    const Path &P = C.From.front();
    if (auto *A = typedRegion(P.Projections))
      return F->getASTContext().hasSameUnqualifiedType(A->getElement(),
                                                       T.getNonReferenceType());
    return !hasReceiver(F) && handleAdapter(F) && !P.Origin &&
           P.Projections.empty() && P.Any.isNull();
  }
  if (T->isReferenceType() || supportedHandle(T) || elementPointer(T))
    return !C.From.empty() && (supportedHandle(T) || elementPointer(T) ||
                               supportedReferent(T.getNonReferenceType()));
  return (T->isArithmeticType() || T->isVoidType()) && C.From.empty();
}

static bool isPureElementAccessor(const Contract &C) {
  return C.Trusted && C.From.size() == 1 && C.Kills.empty() &&
         C.Separate.empty() && C.Same.empty() && !C.Construct && !C.Assign &&
         !C.Relocated && !C.Copies && C.Clears.empty() && C.Stores.empty() &&
         C.Outcomes.empty() && !C.Writes && !C.Invoke && !C.Rebind &&
         !C.InitiallyEmpty && !C.Adapt && C.Uses.empty() &&
         C.From.front().Param == 0 && !C.From.front().Origin &&
         C.From.front().Projections.size() == 1 &&
         typedRegion(C.From.front().Projections) && C.From.front().Any.isNull();
}

// Writing a descriptor does not read its old (possibly stale) target, and
// merges the new dependency into the collection's stored set.
Value Checker::replaceElement(const CallExpr *E, ArrayRef<Value> Args,
                              Value Replacement) {
  const auto *F = E->getDirectCallee();
  Contract C;
  // Only implicit-object members supply the collection as argument zero in
  // addition to their declared parameters.
  if (!trustedContract(F, C) || !isPureElementAccessor(C) || !hasReceiver(F) ||
      cast<CXXMethodDecl>(F)->isVirtual() ||
      Args.size() != F->getNumParams() + 1 || Replacement.Sources.empty())
    return unsupported(E);
  Value Storage = bind(C.From.front(), Args);
  auto *Data = contents(Storage, E->getExprLoc());
  if (!Data)
    return {};
  const Place &Location = Storage.Sources.front();
  if (Location.external() || Data->UnknownPrefix ||
      (Data->Payload.Sources.empty() && !Data->Payload.Dead.isValid()))
    return unsupported(E);
  Replacement.Anchors.clear();
  Data->add(Replacement);
  ++Mutations;
  // Saved slot references are snapshots. Do not keep using their old
  // origins after a write; detached copies and element loans are unaffected.
  for (auto &[Key, Loan] : Slots)
    if (!Loan.Dead.isValid() && llvm::is_contained(Loan.Anchors, Location))
      Loan.Dead = E->getExprLoc();
  Replacement.Anchors.push_back(Location);
  return Replacement;
}

// A reference adapter may change the value category used by overload
// resolution but must not add effects, preconditions or a different origin.
static bool referenceAdapter(const CallExpr *E) {
  auto *F = E->getDirectCallee();
  if (!F || isa<CXXMethodDecl>(F) || E->getNumArgs() != 1 ||
      F->getNumParams() != 1 || !F->getReturnType()->isReferenceType() ||
      !isa<DeclRefExpr>(E->getCallee()->IgnoreParenImpCasts()))
    return false;
  Contract C;
  const auto *Source = contractSource(F);
  return Source && available(F) && C.parse(F, Source) && C.Trusted &&
         C.From.size() == 1 && C.From.front().Projections.empty() &&
         C.From.front().Any.isNull() && !C.From.front().Origin &&
         C.Kills.empty() && C.Stores.empty() && C.Separate.empty() &&
         C.Same.empty() &&
         F->getASTContext().hasSameUnqualifiedType(
             E->getType(), F->getParamDecl(0)->getType().getNonReferenceType());
}

static const ParmVarDecl *forwardedParameter(const Expr *E) {
  while (true) {
    E = E->IgnoreParens();
    if (auto *D = dyn_cast<DeclRefExpr>(E))
      return dyn_cast<ParmVarDecl>(D->getDecl());
    if (auto *Cast = dyn_cast<CastExpr>(E)) {
      if (!isa<ImplicitCastExpr, CXXStaticCastExpr>(Cast) ||
          Cast->getCastKind() != CK_NoOp || !Cast->isGLValue())
        return nullptr;
      E = Cast->getSubExpr();
    } else if (auto *Call = dyn_cast<CallExpr>(E);
               Call && referenceAdapter(Call))
      E = Call->getArg(0);
    else
      return nullptr;
  }
}

// effects_of projects one already-resolved call. No argument evaluation,
// default arguments, local cleanups or unmodeled control flow may be hidden.
static bool projectCall(const FunctionDecl *F, ProjectedCall &Out) {
  auto *Body = dyn_cast_or_null<CompoundStmt>(F->getBody());
  if (!Body || Body->body_empty() || Body->size() > 2 ||
      isa<CXXConstructorDecl, CXXDestructorDecl>(F) ||
      llvm::any_of(F->parameters(), [](const ParmVarDecl *P) {
        return !P->getType()->isReferenceType() ||
               (handle(P->getType()) && !storedHandle(P->getType()));
      }))
    return false;
  // Permit the idiom `target->write(x); return *this;` on single-loan
  // adapters. The result identifies the adapter, not the delegated result.
  if (Body->size() == 2) {
    auto *R = dyn_cast<ReturnStmt>(Body->body_back());
    auto *Deref =
        R && R->getRetValue()
            ? dyn_cast<UnaryOperator>(R->getRetValue()->IgnoreParens())
            : nullptr;
    if (!isa<Expr>(Body->body_front()) || !Deref ||
        Deref->getOpcode() != UO_Deref ||
        !isa<CXXThisExpr>(Deref->getSubExpr()->IgnoreParens()) ||
        !hasReceiver(F) || !F->getReturnType()->isLValueReferenceType() ||
        !handle(F->getReturnType()))
      return false;
    Out.ReturnsSelf = true;
  }
  auto *Return = dyn_cast<ReturnStmt>(Body->body_front());
  auto *E = Return ? Return->getRetValue() : dyn_cast<Expr>(Body->body_front());
  auto *Call = E ? dyn_cast<CallExpr>(E->IgnoreParens()) : nullptr;
  auto *Target = Call ? Call->getDirectCallee() : nullptr;
  if (!Target || Target->isVariadic() || isa<CXXDestructorDecl>(Target) ||
      Target->getNumParams() != Call->getNumArgs())
    return false;
  QualType Result = Target->getReturnType();
  if ((!Result->isVoidType() && !Result->isReferenceType() &&
       !Result->isArithmeticType()) ||
      (Return ? !F->getASTContext().hasSameType(Result, F->getReturnType())
              : !Out.ReturnsSelf && !F->getReturnType()->isVoidType()))
    return false;
  auto bind = [&](const Expr *Arg) {
    auto *P = forwardedParameter(Arg);
    if (!P || P->getDeclContext() != F)
      return false;
    Out.Inputs.push_back(hasReceiver(F) + P->getFunctionScopeIndex());
    return true;
  };
  if (auto *M = dyn_cast<CXXMemberCallExpr>(Call)) {
    if (!hasReceiver(Target) || cast<CXXMethodDecl>(Target)->isVirtual())
      return false;
    auto *Self = M->getImplicitObjectArgument();
    if (hasReceiver(F) && isa<CXXThisExpr>(Self))
      Out.Inputs.push_back(0);
    else if (auto *Field = dyn_cast<MemberExpr>(Self->IgnoreParenImpCasts());
             Field && hasReceiver(F) && isa<CXXThisExpr>(Field->getBase()) &&
             Field->getMemberDecl() ==
                 handleField(cast<CXXMethodDecl>(F)->getParent()))
      Out.Inputs.push_back(0);
    else if (!bind(Self))
      return false;
  } else if (hasReceiver(Target) ||
             !isa<DeclRefExpr>(Call->getCallee()->IgnoreParenImpCasts()))
    return false;
  for (unsigned I = 0; I < Call->getNumArgs(); ++I)
    if (!Target->getParamDecl(I)->getType()->isReferenceType() ||
        !bind(Call->getArg(I)))
      return false;
  Out.Target = Target;
  return true;
}

void Checker::applyEffects(const Effects &E, const FunctionDecl *F,
                           ArrayRef<Value> Args, SourceLocation Loc,
                           const Value *Init) {
  if (E.Storage) {
    bool Initializing = isa<CXXConstructorDecl>(F);
    const Value *Object =
        Initializing ? (Init ? Init : Destination) : &Args.front();
    transfer(*E.Storage, Args, Object, Initializing, Loc);
    return;
  }
  SmallVector<Value, 4> Forwarded;
  SmallVector<QualType, 4> Refs;
  if (const auto &Do = E.Construct ? E.Construct : E.Assign)
    for (unsigned I : Do->Args) {
      Forwarded.push_back(Args[I]);
      Refs.push_back(inputType(F, I));
    }
  for (const Path &P : E.Kills) {
    Value K = bind(P, Args);
    if (K.Sources.empty()) {
      error(Loc, "cannot establish invalidation target");
      return;
    }
    kill(K, P, Loc, Forwarded);
    if (Failed)
      return;
  }
  // The rest runs on behalf of an operation that's still using its receiver.
  if (hasReceiver(F))
    Operating.emplace_back(Args.front(), record(inputType(F, 0)));
  llvm::scope_exit Finish([&] {
    if (hasReceiver(F))
      Operating.pop_back();
  });
  if (E.Construct) {
    construct(E.Construct->Where, E.Construct->Type,
              hasReceiver(F) ? &Args.front() : Destination, Refs, Forwarded,
              Loc);
  } else if (E.Assign) {
    QualType T = E.Assign->Type;
    QualType Ref = Refs.front();
    QualType Source = Ref.getNonReferenceType();
    if (!supportedElement(Source) || Args.front().Sources.empty() ||
        Forwarded.front().Sources.empty()) {
      error(Loc, "unsupported forwarded assignment argument");
      return;
    }
    if (T->isArithmeticType() && Source->isArithmeticType())
      return;
    auto *Method =
        T->isRecordType() ? selectAssignment(S, T, Ref, Loc) : nullptr;
    if (!Method) {
      error(Loc, "unsupported delegated assignment or argument conversion");
      return;
    }
    Value Site = Args.front().project(E.Assign->Where);
    delegate(Method, &Site, {Site, Forwarded.front()}, Loc);
  }
}

// Follow one representative loan into each entry allocation through the
// ordinary slot dataflow. Restrict exported transfers to independent owners
// of scalars: no hidden input loan can refer to a different generation.
void Checker::trackStorage() {
  QualType Result = Function->getReturnType();
  if (hasReceiver(Function) || Spec.Infer->Callable ||
      (!Spec.Infer->OwnerParameter && !Result->isVoidType() &&
       (Result->isReferenceType() || !scalarStorage(Result))) ||
      isa<CXXConstructorDecl>(Function))
    return;
  SmallVector<Witness, 0> Tracked;
  for (auto *Param : Function->parameters()) {
    QualType T = Param->getType();
    if (T->isArithmeticType())
      continue;
    auto *A = scalarStorage(T);
    if (!A ||
        (Param != Spec.Infer->OwnerParameter &&
         (!T->isReferenceType() || T.getNonReferenceType().isConstQualified())))
      return;
    Path In{Param->getFunctionScopeIndex(), false, {A}};
    Tracked.push_back({{Param, A}, {In, {}}});
  }
  Witnesses = std::move(Tracked);
  for (const auto &W : Witnesses)
    Slots[W.Key] = bind(W.Flow.Before, Inputs);
}

bool Checker::trackable(const Place &P) const {
  if (!P.identifiesSequence())
    return false;
  if (!P.external())
    return true;
  return llvm::any_of(Witnesses, [&](const Witness &W) {
    return P == bind(W.Flow.Before, Inputs).Sources.front();
  });
}

void Checker::finishStorage() {
  // Replace kills expressed relative to the *current* owner with the fate
  // of each *entry* allocation, including exits that bypassed the transfer.
  for (auto &W : Witnesses) {
    const Path &In = W.Flow.Before;
    llvm::erase_if(Spec.Kills, [&](const Path &P) {
      return In.Param == P.Param && In.Projections == P.Projections;
    });
    if (!W.Flow.After.empty() &&
        (W.Flow.After.size() != 1 || !(W.Flow.After.front() == In))) {
      Spec.Infer->Flows.push_back(std::move(W.Flow));
    } else if (W.Flow.MayDie || W.Flow.After.empty()) {
      Path Dead = In;
      Dead.Destroys = true;
      Spec.Kills.push_back(Dead);
    }
  }
}

void Checker::renameStorage(ArrayRef<StorageFlow> Flows, SourceLocation Loc) {
  if (!MovedInput && llvm::any_of(Flows, [](const StorageFlow &F) {
        return F.Before.external() || llvm::any_of(F.After, [](const Place &P) {
                 return P.external();
               });
      })) {
    MovedInput = true;
    for (unsigned I = 0; I < Witnesses.size(); ++I)
      for (unsigned J = 0; J < I; ++J) {
        unsigned A = Witnesses[J].Flow.Before.Param,
                 B = Witnesses[I].Flow.Before.Param;
        if (overlaps(Inputs[A].Sources.front(), Inputs[B].Sources.front()))
          Spec.Separate.emplace_back(Path{A}, Path{B});
      }
  }
  if (!llvm::all_of(Flows,
                    [&](const StorageFlow &F) { return consumes(F.Before); }))
    ++Mutations;
  Memory.forEachLoan([&](Value &Loan) { Loan.transfer(Flows, Loc); });
}

void Checker::transfer(const Contract::Transfer &Move, ArrayRef<Value> Args,
                       const Value *Object, bool Initializing,
                       SourceLocation Loc) {
  Value Src = bind(Move.Source, Args);
  Value Dst = Object ? Object->project(Move.Target.Projections) : Value();
  if (Src.Sources.empty() || (Object && Dst.Sources.empty())) {
    error(Loc, "unknown storage transfer endpoint");
    return;
  }
  // A collection of handles transfers two distinct things: addresses of
  // the descriptors, and their contents. The latter still point outside.
  if (storedHandle(typedRegion(Move.Source.Projections)->getElement())) {
    auto *From = contents(Src, Loc);
    auto *To = Object ? contents(Dst, Loc) : nullptr;
    if (!From || !To || From->UnknownPrefix || Src.Sources.front().external() ||
        Dst.Sources.front().external()) {
      error(Loc, "cannot transfer unknown collection contents");
      return;
    }
    if (From == To) {
      if (!Move.Exchange) {
        kill(Dst, Move.Target, Loc, {});
        *To = Contents{};
      }
      return;
    }
    if (Move.Exchange)
      std::swap(*From, *To);
    else {
      if (!Initializing)
        kill(Dst, Move.Target, Loc, {});
      *To = std::move(*From);
      *From = Contents{};
    }
    const Place &A = Src.Sources.front(), &B = Dst.Sources.front();
    if (Move.Exchange)
      renameStorage({{A, {B}}, {B, {A}}}, Loc);
    else
      renameStorage({{A, {B}}}, Loc);
    return;
  }
  auto known = [&](const Place &P) { return trackable(P); };
  if (!Object || !llvm::all_of(Src.Sources, known) ||
      !llvm::all_of(Dst.Sources, known) ||
      Src.Sources.size() * Dst.Sources.size() > 64) {
    if (!Initializing)
      kill(Dst, Move.Target, Loc, {});
    kill(Src, Move.Source, Loc, {});
    return;
  }
  // The owner expressions can themselves select among several objects.
  SmallVector<std::pair<Place, Place>, 2> Choices;
  for (const Place &A : Src.Sources)
    for (const Place &B : Dst.Sources)
      Choices.emplace_back(A, B);
  checkChoice(Choices, [&](const auto &Endpoints) {
    const auto &[A, B] = Endpoints;
    if (A == B && Move.Exchange)
      return;
    if (!Initializing && !Move.Exchange)
      kill(Value(B), Move.Target, Loc, {});
    if (Failed || A == B)
      return;
    if (Move.Exchange)
      renameStorage({{A, {B}}, {B, {A}}}, Loc);
    else
      renameStorage({{A, {B}}}, Loc);
  });
}

static Expr *operand(Sema &S, QualType T, SourceLocation Loc) {
  return new (S.Context) OpaqueValueExpr(Loc, T.getNonReferenceType(),
                                         Expr::getValueKindForType(T));
}

// Resolve a call of a function object without evaluating it. In particular
// select the specialization of a generic lambda for this argument.
static const CXXMethodDecl *callOperator(Sema &S, QualType Object,
                                         ArrayRef<QualType> Types,
                                         SourceLocation Loc) {
  EnterExpressionEvaluationContext Unevaluated(
      S, Sema::ExpressionEvaluationContext::Unevaluated);
  SmallVector<Expr *, 2> Args;
  for (QualType T : Types)
    Args.push_back(operand(S, T, Loc));
  auto Result = S.BuildCallToObjectOfClassType(
      nullptr, operand(S, S.Context.getLValueReferenceType(Object), Loc), Loc,
      Args, Loc);
  auto *Call = Result.isUsable()
                   ? dyn_cast<CallExpr>(Result.get()->IgnoreImplicit())
                   : nullptr;
  auto *Op =
      Call ? dyn_cast_or_null<CXXMethodDecl>(Call->getDirectCallee()) : nullptr;
  return Op && hasReceiver(Op) && Op->getNumParams() == Types.size() ? Op
                                                                     : nullptr;
}

// x | f(a) means f(x, a). Apply that call's own contract instead of having the
// pipe restate which combinations of ranges and adapters are supported.
Value Checker::compose(const FunctionDecl *F, const Value &Range,
                       const Value &Bound, SourceLocation Loc) {
  const CXXMethodDecl *Direct = nullptr;
  if (auto *Make = Bound.Partial) {
    QualType T = Make->getParamDecl(0)->getType().getNonReferenceType();
    T = T.getUnqualifiedType();
    // The closure forwards its bound argument with its own value category.
    T = F->getParamDecl(1)->getType()->isLValueReferenceType()
            ? S.Context.getLValueReferenceType(T)
            : S.Context.getRValueReferenceType(T);
    Direct = callOperator(S, Make->getFunctionObjectParameterType(),
                          {F->getParamDecl(0)->getType(), T}, Loc);
  }
  if (!Direct) {
    error(Loc, "unsupported adapter composition");
    return {};
  }
  Value Argument = Bound;
  Argument.Partial = nullptr;
  return apply(Direct, {Value(), Range, Argument}, Loc);
}

// Call the stored projection on one element of the underlying range, whose
// type is that of dereferencing the underlying iterator. The body runs now, so
// it reads its captures from the current state rather than from when the view
// was created. Its result is whatever the call returns: a reference, a handle
// or a new object, which is constructed in place of the read.
Value Checker::readProjected(const Value &Range, QualType Element,
                             SourceLocation Loc, const Value *Init) {
  auto *L = Range.Callback;
  const auto *Lent =
      Range.Sources.empty() ? nullptr : typedRegion(Range.Sources.front().Path);
  if (Element.isNull() && Lent)
    Element = S.Context.getLValueReferenceType(Lent->getElement());
  const CXXMethodDecl *Op =
      L && !Element.isNull() ? L->getCallOperator() : nullptr;
  if (Op && Op->getDescribedFunctionTemplate())
    Op = callOperator(S, S.Context.getCanonicalTagType(L->getLambdaClass()),
                      Element, Loc);
  auto *Body = Op ? dyn_cast_or_null<CompoundStmt>(Op->getBody()) : nullptr;
  auto *Ret = Body && Body->size() == 1
                  ? dyn_cast<ReturnStmt>(Body->body_back())
                  : nullptr;
  auto *P = Op && Op->getNumParams() == 1 ? Op->getParamDecl(0) : nullptr;
  if (!Ret || !P || L->capture_size() != Range.Captures.size() ||
      Op->isVariadic() || Op->isDependentContext() ||
      Slots.count({P, nullptr})) {
    error(Loc, "expected a unary projection returning a single expression");
    return {};
  }
  // Initializing a parameter could itself run a conversion before the body.
  QualType From = Element.getNonReferenceType(), To = P->getType();
  bool ByValue = !To->isReferenceType() && storedHandle(To);
  if (!ByValue && !directArgument(S.Context, From, To)) {
    error(Loc, "unsupported parameter initialization in deferred call");
    return {};
  }
  unsigned Before = Mutations;
  Value Input;
  if (!From->isArithmeticType() || Element->isReferenceType()) {
    Input.Sources = Range.Sources;
    // A stored descriptor lends its own dependency, not that of its slot.
    if (storedHandle(From) && Lent && storedHandle(Lent->getElement())) {
      Input = readStored(Input, false, Loc);
      Input.Anchors.append(Range.Sources.begin(), Range.Sources.end());
    }
  }
  if (ByValue && !Failed)
    Input = makeHandle(To, nullptr, Element, Input, Loc);
  else if (To->isReferenceType() && Input.Sources.empty())
    error(Loc, "unsupported temporary in deferred call");
  QualType Out = Op->getReturnType();
  bool Fresh = !Out->isReferenceType() && !handle(Out);
  if (handle(Out) ? !storedHandle(Out)
                  : !supportedElement(Out.getNonReferenceType()) ||
                        (Fresh && !canDestroy(Out)))
    error(Loc, "unsupported projection result");
  if (Failed)
    return {};
  SmallVector<Slot, 2> Bound;
  for (auto [Capture, V] : llvm::zip_equal(L->captures(), Range.Captures)) {
    Slot Key{captureRoot(Capture), nullptr};
    if (Slots.try_emplace(Key, V).second)
      Bound.push_back(Key);
  }
  if (To->isReferenceType() || ByValue)
    Slots[{P, nullptr}] = Input;
  Calls.push_back(Loc);
  Value Result = eval(Ret->getRetValue(), Fresh ? Init : nullptr);
  Calls.pop_back();
  Slots.erase({P, nullptr});
  for (auto Key : Bound)
    Slots.erase(Key);
  if (Before != Mutations)
    error(Loc, "deferred call must be lifetime-neutral");
  if (Fresh)
    return {};
  if (!Out->isReferenceType())
    Result.Anchors.clear();
  // An input temporary expires at the caller's full-expression, not on
  // return from the projection. Anything created by the body does not last.
  if (Result.Sources.empty() ||
      (handle(Out) && Out->isReferenceType() && Result.Anchors.empty()) ||
      llvm::any_of(Result.Sources, [&](const Place &Source) {
        return Source.Root == P ||
               (Source.Temporary && !Source.Root &&
                !isa<StringLiteral>(Source.Temporary) &&
                !llvm::any_of(Input.Sources, [&](const Place &A) {
                  return A.sameRoot(Source);
                }));
      }))
    error(Loc, "projection result depends on transient storage");
  return Result;
}

// A predicate may run repeatedly, so verify that it has no lifetime effects.
// A projection runs only when an element is read. Bind its environment now,
// but obtain any reference into a captured owner from the state at that read.
Value Checker::adapt(const Contract &C, const FunctionDecl *F,
                     ArrayRef<Value> Args, SourceLocation Loc,
                     const Value *Init) {
  if (C.Adapt == Contract::Compose)
    return compose(F, Args.front(), Args.back(), Loc);
  if (C.Adapt == Contract::Yield) {
    // The element type of the underlying range is known to the library.
    return readProjected(*Args.front().part(*C.BoundPart), C.ProjectionArgument,
                         Loc, Init);
  }
  const Value &Fn =
      C.Adapt == Contract::Partial ? Args.back() : Args[C.Callable];
  auto *L = Fn.Callback;
  // The closure can be copied along with references to known variables.
  if (L ? L->capture_size() != Fn.Captures.size() : C.Adapt == Contract::Map) {
    error(Loc, "expected a projection with known reference captures");
    return {};
  }
  if (C.Adapt == Contract::Partial) {
    Value Bound;
    Bound.Partial = cast<CXXMethodDecl>(F);
    Bound.Callback = L;
    Bound.Captures = Fn.Captures;
    return Bound;
  }
  // A view of an owner refers to that object, not just to its elements.
  const Path &Base = C.From.front();
  Value Input = bind(Base, Args);
  Input.Object.reset();
  Input.Anchors.clear();
  Input.Pinned |= !Base.Origin;
  // So does a handle whose representation is a pointer to an owner. Its
  // elements are the owner's, and don't outlive them.
  if (auto *Field = handleField(record(inputType(F, Base.Param)));
      Base.Origin && Field && region(Field->getType()->getPointeeType())) {
    auto *A = singleRegion(record(Field->getType()->getPointeeType()));
    if (!A) {
      error(Loc, "unsupported adapter composition");
      return {};
    }
    Input = Input.project(Projection(A));
    Input.Pinned = true;
  }
  if (C.Adapt == Contract::Map) {
    if (Input.Callback || !Input.Parts.empty()) {
      error(Loc, "unsupported adapter composition");
      return {};
    }
    Input.Callback = L;
    Input.Captures = Fn.Captures;
    return Input;
  }
  auto *Op = L ? L->getCallOperator() : nullptr;
  auto *Body = Op ? dyn_cast_or_null<CompoundStmt>(Op->getBody()) : nullptr;
  auto *Ret = Body && Body->size() == 1
                  ? dyn_cast<ReturnStmt>(Body->body_back())
                  : nullptr;
  auto *P = Op && Op->getNumParams() == 1 ? Op->getParamDecl(0) : nullptr;
  if (!Ret || !P || L->capture_size() || Op->isVariadic() ||
      Op->isDependentContext() || Slots.count({P, nullptr}) ||
      !Op->getReturnType()->isBooleanType()) {
    error(Loc, "expected a captureless scalar predicate");
    return {};
  }
  auto *A = typedRegion(Base.Projections);
  if (!A || !A->getElement()->isArithmeticType() ||
      !S.Context.hasSameUnqualifiedType(P->getType().getNonReferenceType(),
                                        A->getElement())) {
    error(Loc, "unsupported conversion in deferred call");
    return {};
  }
  if (P->getType()->isReferenceType())
    Slots[{P, nullptr}] = Input;
  unsigned Before = Mutations;
  Calls.push_back(Loc);
  eval(Ret->getRetValue());
  Calls.pop_back();
  Slots.erase({P, nullptr});
  if (Before != Mutations)
    error(Loc, "deferred call must be lifetime-neutral");
  return Input;
}

Value Checker::apply(const FunctionDecl *F, ArrayRef<Value> Args,
                     SourceLocation Loc, const CallExpr *Call,
                     const Value *Init) {
  // A verified or trusted implementation is not a bound on its overrides.
  if (auto *M = dyn_cast<CXXMethodDecl>(F);
      M && M->isVirtual() && !M->hasAttr<FinalAttr>() &&
      !M->getParent()->hasAttr<FinalAttr>()) {
    auto *Access =
        Call ? dyn_cast<MemberExpr>(Call->getCallee()->IgnoreParenImpCasts())
             : nullptr;
    if (!Access || Access->performsVirtualDispatch(S.getLangOpts())) {
      error(Loc,
            "virtual dispatch has no lifetime contract covering overrides");
      return {};
    }
  }
  Contract Trusted;
  auto I = Specs.find(F->getCanonicalDecl());
  bool Imported = I == Specs.end() && trustedContract(F, Trusted);
  if (I == Specs.end() && !Imported) {
    // An operation resolved for a contract might not be named by the actual
    // implementation, e.g. if that unwraps its iterators. Check its body too.
    if (!F->isDefined() && contractSource(F) && F->isImplicitlyInstantiable())
      S.InstantiateFunctionDefinition(Loc, const_cast<FunctionDecl *>(F),
                                      /*Recursive=*/true);
    addContracts(S, Specs);
    I = Specs.find(F->getCanonicalDecl());
  }
  if (I == Specs.end() && !Imported) {
    error(Loc, "call to '" + F->getNameAsString() +
                   "' has no verified lifetime contract");
    return {};
  }
  Contract &C = I == Specs.end() ? Trusted : I->second;
  if (Args.size() != F->getNumParams() + hasReceiver(F)) {
    error(Loc, "unsupported call argument list");
    return {};
  }
  if (C.Contextual || (!Call && (C.Rebind || C.Invoke ||
                                 (C.Infer && C.Infer->OwnerParameter)))) {
    error(Loc, "cannot project a call requiring caller slots");
    return {};
  }
  if (C.Infer) {
    if (C.Infer->Status == Inference::Pending)
      Checker(S, Specs, F, C).run();
    if (C.Infer->Status != Inference::Complete) {
      error(Loc, "recursive or invalid inferred lifetime contract");
      return {};
    }
  }
  for (unsigned I = 0; I != Args.size(); ++I) {
    const auto &Parts = Args[I].Parts;
    auto Names = dependencies(inputType(F, I));
    if (Parts.empty() && Names.size() <= 1)
      continue;
    if (Names.size() != Parts.size()) {
      error(Loc, "cannot establish argument dependencies");
      return {};
    }
    for (unsigned J = 0; J != Parts.size(); ++J)
      if (C.needs(I, J + 1))
        use(Parts[J], Loc, Names[J]);
  }
  if (Failed)
    return {};
  if (C.Project) {
    if (Projections.size() >= 32 || llvm::is_contained(Projections, F)) {
      error(Loc, "recursive lifetime projection");
      return {};
    }
    SmallVector<Value, 4> Bound;
    for (unsigned I : C.Project->Inputs)
      Bound.push_back(Args[I]);
    Projections.push_back(F);
    Value Result = apply(C.Project->Target, Bound, Loc);
    Projections.pop_back();
    if (C.Project->ReturnsSelf)
      return Args.front();
    return F->getReturnType()->isVoidType() ? Value{} : Result;
  }
  if (C.BoundPart) {
    const Value *Bound = Args.front().part(*C.BoundPart);
    if (!Bound || (!Bound->Pinned && !Bound->Callback)) {
      error(Loc, "operation requires a checked callable binding");
      return {};
    }
  }
  if (C.Adapt == Contract::Partial) {
    QualType T = F->getParamDecl(0)->getType().getNonReferenceType();
    if (!T->isArithmeticType() &&
        (!Args.back().Callback ||
         record(T) != Args.back().Callback->getLambdaClass())) {
      error(Loc, "unmodeled partial application");
      return {};
    }
  }
  if (C.Adapt)
    return adapt(C, F, Args, Loc, Init);
  if (C.InvokeOne) {
    invokeOne(*C.InvokeOne, F, Args, Loc);
    return {};
  }
  if (C.Factory) {
    Value Closure;
    Closure.Callback = C.Factory;
    for (auto &Capture : C.Factory->captures()) {
      auto *P = cast<ParmVarDecl>(Capture.getCapturedVar());
      const Value &V = Args[P->getFunctionScopeIndex()];
      if (V.Sources.empty()) {
        error(Loc, "cannot establish capture origin");
        return {};
      }
      Closure.capture(V);
    }
    return Closure;
  }
  SmallVector<Value, 4> Actuals;
  std::map<unsigned, Contents> Snapshots;
  auto emptySnapshot = [&](unsigned I) {
    auto It = Snapshots.find(I);
    return It != Snapshots.end() && It->second.Payload.Sources.empty();
  };
  if (C.Infer) {
    for (const auto &[Target, Source] : C.Infer->Invariants) {
      checkInvariant(bind(Target, Args), bind(Source, Args), Loc);
      if (Failed)
        return {};
    }
    ArrayRef<Value> Env;
    if (auto *P = C.Infer->Callable)
      Env = Args[hasReceiver(F) + P->getFunctionScopeIndex()].Captures;
    if (Env.size() != C.Infer->Captures.size() ||
        llvm::any_of(Env, [](const Value &V) { return V.Sources.empty(); })) {
      error(Loc, "unknown closure environment");
      return {};
    }
    if (!Env.empty() || !C.Infer->Reads.empty()) {
      Actuals.append(Args.begin(), Args.end());
      Actuals.append(Env.begin(), Env.end());
      for (const auto &R : C.Infer->Reads) {
        Value Storage = bind(R.Collection, Args);
        if (R.All) {
          auto *Data = contents(Storage, Loc);
          if (!Data)
            return {};
          auto &Copy = Snapshots[Actuals.size()];
          Copy = snapshot(Storage, *Data, Loc);
          Actuals.push_back(Copy.Payload);
        } else
          Actuals.push_back(readStored(Storage, false, Loc));
        if (Failed)
          return {};
      }
      Args = Actuals;
    }
    for (const auto &R : C.Infer->Requires) {
      if (emptySnapshot(R.Use.Param))
        continue;
      Value Kills = bind(R.Kill, Args), Uses = bind(R.Use, Args);
      if (Kills.Sources.empty() || Uses.Sources.empty()) {
        error(Loc, "cannot establish callback argument origin");
        return {};
      }
      for (const Place &K : Kills.Sources)
        for (const Place &P : Uses.Sources)
          requireSurvival(K, R.Kill.Destroys, P, Loc, R.Where, R.Callback);
      if (Failed)
        return {};
    }
  }
  for (const auto &[X, Y] : C.Separate) {
    Value A = bind(X, Args), B = bind(Y, Args);
    if (A.Sources.empty() || B.Sources.empty()) {
      error(Loc, "cannot establish argument origin");
      return {};
    }
    for (const Place &P : A.Sources)
      for (const Place &Q : B.Sources) {
        if (!overlaps(P, Q))
          continue;
        if (!Spec.Infer || P.sameRoot(Q)) {
          error(Loc, "cannot prove arguments are disjoint");
          return {};
        }
        Spec.Separate.emplace_back(inputPath(P, Loc), inputPath(Q, Loc));
      }
  }
  for (const auto &[X, Y] : C.Same)
    if (!requireSame(bind(X, Args), bind(Y, Args), Loc))
      error(Loc, "cannot prove arguments belong to the same sequence");
  if (Failed)
    return {};
  Value Inserted;
  if (C.Construct && storedHandle(C.Construct->Type)) {
    Value Storage = Args.front().project(C.Construct->Where);
    SmallVector<QualType, 4> Refs;
    SmallVector<Value, 4> Forwarded;
    for (unsigned I : C.Construct->Args) {
      Refs.push_back(inputType(F, I));
      Forwarded.push_back(Args[I]);
    }
    Inserted = makeHandle(C.Construct->Type, &Storage, Refs, Forwarded, Loc);
    if (Inserted.Sources.empty()) {
      error(Loc, "cannot establish stored dependency");
      return {};
    }
    // Copying a descriptor before relocation is safe, but retaining a
    // pointer into the storage being relocated is not.
    for (const Place &K : Storage.Sources)
      protect(K, Inserted, false, Loc,
              "relocation may invalidate the stored dependency");
    if (Failed)
      return {};
    relocate(C, Args.front(), Loc);
    if (Failed)
      return {};
    if (auto *Data = contents(Storage, Loc))
      Data->add(Inserted);
  } else if (C.Outcomes.empty()) {
    applyEffects(C, F, Args, Loc, Init);
    if (C.Relocated && !Failed)
      relocate(C, Args.front(), Loc);
  } else {
    checkChoice(C.Outcomes,
                [&](const Effects &Arm) { applyEffects(Arm, F, Args, Loc); });
  }
  if (Failed)
    return {};
  if (C.Copies) {
    copyElements(*C.Copies, F, Args, Init ? Init : Destination, Loc);
    if (Failed)
      return {};
  }
  if (Init && C.InitiallyEmpty &&
      storedHandle(C.InitiallyEmpty->getElement())) {
    if (auto *Data = contents(Init->project(Projection(C.InitiallyEmpty)), Loc))
      Data->UnknownPrefix = false;
  }
  for (const Path &P : C.Clears) {
    if (auto *Data = contents(bind(P, Args), Loc))
      *Data = Contents{false};
  }
  if (C.Infer && Init)
    for (const auto &R : C.Infer->ResultRegions)
      if (storedHandle(typedRegion(R)->getElement())) {
        auto *Data = contents(Init->project(R), Loc);
        if (!Data)
          return {};
        *Data = Contents{false};
      }
  for (const auto &Store : C.Stores) {
    bool ToResult = Store.Target.Param == Path::Result;
    if (ToResult && !Init)
      continue;
    auto Storage = ToResult ? Init->project(Store.Target.Projections)
                            : bind(Store.Target, Args);
    auto *Data = contents(Storage, Loc);
    if (!Data)
      return {};
    Value Loan;
    for (const auto &From : Store.Sources) {
      if (emptySnapshot(From.Param))
        continue;
      Value V = From.Param == Path::Result ? Init->project(From.Projections)
                                           : bind(From, Args);
      if (V.Sources.empty()) {
        error(Loc, "cannot establish stored dependency");
        return {};
      }
      Loan.merge(V);
    }
    if (!Loan.empty()) {
      Loan.Anchors.clear();
      Data->add(Loan);
    }
    if (!ToResult)
      ++Mutations;
  }
  if (C.Infer && !C.Infer->Flows.empty()) {
    SmallVector<StorageFlow, 2> Flows;
    // A discarded owner still lives to the end of the full-expression.
    Value Temporary;
    if (!Init && Call)
      Temporary = Value(Place{nullptr, Call});
    const Value &Result = Init ? *Init : Temporary;
    for (const auto &F : C.Infer->Flows) {
      Value Before = bind(F.Before, Args);
      Value After;
      bool Lost = F.MayDie;
      for (const auto &P : F.After) {
        if (P.Param == Path::Result) {
          Lost |= Result.Sources.empty();
          After.merge(Result.project(P.Projections));
        } else
          After.merge(bind(P, Args));
      }
      if (Lost || !Before.hasUniquePath() ||
          !trackable(Before.Sources.front()) ||
          !llvm::all_of(After.Sources,
                        [&](const Place &P) { return trackable(P); })) {
        Path Dead = F.Before;
        Dead.Destroys = true;
        kill(Before, Dead, Loc, {});
      } else
        Flows.push_back({Before.Sources.front(), std::move(After.Sources)});
    }
    if (!Flows.empty())
      renameStorage(Flows, Loc);
  }
  if (C.Writes)
    applyWrites(*C.Writes, F, Args, Loc);
  if (C.Rebind && Call)
    store(Call->getArg(C.Rebind->first.Param), bind(C.Rebind->second, Args));
  if (C.Invoke && Call)
    applyCallback(Call, F->getParamDecl(C.Invoke->first.Param),
                  Args[C.Invoke->first.Param], bind(C.Invoke->second, Args));
  if (C.Infer && C.Infer->ReturnsCallable)
    return Args[hasReceiver(F) + C.Infer->Callable->getFunctionScopeIndex()];
  Value Result;
  unsigned N = dependencies(outputType(F)).size();
  if (N > 1 && !F->getReturnType()->isReferenceType())
    Result.Parts.resize(N);
  for (const Path &P : C.From) {
    Value V = bindResult(P, Args, F->getReturnType());
    // Primitive accessors name the slot. Inferred results already separate
    // the descriptor's anchor from the (possibly typed) payload region.
    if (!C.Infer && F->getReturnType()->isReferenceType() &&
        storedHandle(F->getReturnType()) && typedRegion(P.Projections)) {
      Value Loan = C.Construct ? Inserted : readStored(V, false, Loc);
      if (C.Construct)
        use(Loan, Loc);
      Loan.Anchors.append(V.Sources.begin(), V.Sources.end());
      V = std::move(Loan);
    } else if (!F->getReturnType()->isReferenceType() ||
               !handle(F->getReturnType()))
      V.Anchors.clear();
    if (V.empty()) {
      error(Loc, "cannot establish result origin");
      return {};
    }
    if (!handle(outputType(F)) && P.Origin)
      V.Pinned = false;
    if (N > 1 && P.ResultPart)
      Result.Parts[P.ResultPart - 1].merge(V);
    else
      Result.merge(V);
  }
  if (llvm::any_of(Result.Parts,
                   [](const Value &Part) { return Part.empty(); }))
    error(Loc, "incomplete result dependencies");
  if (C.Infer)
    for (const auto &P : C.Infer->Anchors) {
      auto Slot = bind(P, Args);
      Result.Anchors.append(Slot.Sources.begin(), Slot.Sources.end());
    }
  if (C.Infer && C.Infer->ReturnedProjection)
    Result.Callback = C.Infer->ReturnedProjection;
  // A call selecting a subowner does not identify which element was chosen.
  if (F->getReturnType()->isReferenceType() && region(F->getReturnType()))
    Result.Selection.reset();
  return Result;
}

// Match only an already-instantiated generic lambda with an exact reference
// binding. No conversions, overload sets or new instantiations during checking.
static const FunctionDecl *visitorArm(const LambdaExpr *L, QualType T) {
  auto *Template = L->getLambdaClass()->getDependentLambdaCallOperator();
  if (!Template || Template->getTemplateParameters()->size() != 1 ||
      !Template->getTemplateParameters()->getParam(0)->isImplicit())
    return nullptr;
  const FunctionDecl *Match = nullptr;
  for (auto *Op : Template->specializations()) {
    if (Op->isVariadic() || Op->getNumParams() != 1 ||
        !Op->getASTContext().hasSameType(Op->getParamDecl(0)->getType(), T))
      continue;
    if (Match || !Op->hasBody() || !Op->getReturnType()->isVoidType())
      return nullptr;
    Match = Op;
  }
  return Match;
}

void Checker::invokeOne(const Contract::Choice &C, const FunctionDecl *F,
                        ArrayRef<Value> Args, SourceLocation Loc) {
  const auto *L = Args[C.Callable].Callback;
  const auto &Base = Args[C.Base.Param];
  if (Visiting || !L || !L->isGenericLambda() || L->capture_size() ||
      Base.Sources.empty()) {
    error(Loc, "expected a captureless generic visitor and a known alternative "
               "source");
    return;
  }
  QualType Self =
      F->getParamDecl(C.Base.Param)->getType().getNonReferenceType();
  Visiting = true;
  checkChoice(C.Regions, [&](auto *Region) {
    QualType T =
        S.Context.getQualifiedType(Region->getElement(), Self.getQualifiers());
    auto *Op = visitorArm(L, S.Context.getLValueReferenceType(T));
    if (!Op || !supportedElement(T)) {
      error(Loc, "cannot verify every visitor alternative");
      return;
    }
    Slot Param{Op->getParamDecl(0), nullptr};
    Slots[Param] = Base.project(Projection(Region));
    Calls.push_back(Loc);
    statement(Op->getBody());
    Calls.pop_back();
    Slots.erase(Param);
  });
  Visiting = false;
}

// writes(out, in) promises lifetime-neutral iteration and lvalue projections
// of the two input loans. It does *not* promise a harmless assignment. Ask
// Sema to resolve *out = *in, including conversions, then check that operation
// zero or more times. Both positions must survive for the next iteration.
void Checker::applyWrites(const Contract::Write &W, const FunctionDecl *F,
                          ArrayRef<Value> Args, SourceLocation Loc) {
  if (Args[W.Input].Sources.empty() || Args[W.Output].Sources.empty() ||
      !Operands.empty()) {
    error(Loc, "unknown or recursive output operation");
    return;
  }
  EnterExpressionEvaluationContext Unevaluated(
      S, Sema::ExpressionEvaluationContext::Unevaluated);
  auto deref = [&](unsigned I) {
    QualType T = F->getParamDecl(I)->getType();
    auto *Iterator = new (S.Context) OpaqueValueExpr(Loc, T, VK_LValue);
    auto Result = S.BuildUnaryOp(nullptr, Loc, UO_Deref, Iterator);
    return Result.isUsable() ? Result.get() : nullptr;
  };
  auto *In = deref(W.Input), *Out = deref(W.Output);
  if (!In || !Out || !In->isLValue() || !Out->isLValue()) {
    error(Loc, "unsupported iterator projection");
    return;
  }
  if (In->getType()->isArithmeticType() && Out->getType()->isArithmeticType())
    return;
  auto Assignment = S.BuildBinOp(nullptr, Loc, BO_Assign, Out, In);
  if (!Assignment.isUsable() || !isa<CXXOperatorCallExpr>(Assignment.get()) ||
      (Assignment.get()->isPRValue() &&
       Assignment.get()->getType()->isRecordType())) {
    error(Loc, "unsupported output assignment");
    return;
  }
  Slot Input{F->getParamDecl(W.Input), nullptr};
  Slot Output{F->getParamDecl(W.Output), nullptr};
  Slots[Input] = Args[W.Input];
  Slots[Output] = Args[W.Output];
  Slots[Input].Object.reset();
  Slots[Output].Object.reset();
  Operands[In] = Input;
  Operands[Out] = Output;
  llvm::scope_exit Finish([&] {
    Operands.clear();
    Slots.erase(Input);
    Slots.erase(Output);
  });
  repeat(Loc, [&] {
    eval(Assignment.get());
    if (Failed)
      return;
    if (Slots.at(Input).Dead.isValid()) {
      error(Loc, "output assignment may invalidate the input sequence");
      return;
    }
    use(Slots.at(Input), Loc);
    use(Slots.at(Output), Loc);
  });
}

// A call may run the callback zero or more times. Evaluate its effects in the
// caller, where captures are bound, and keep a witness to test disjointness.
void Checker::applyCallback(const CallExpr *Call, const ParmVarDecl *Callback,
                            const Value &Closure, Value Protected) {
  const auto *L = Closure.Callback;
  SourceLocation Loc = Call->getExprLoc();
  if (!L || !Calls.empty() || Protected.Sources.empty() ||
      L->isGenericLambda()) {
    error(Loc, "expected a direct callback with known captures");
    return;
  }
  auto *Op = L->getCallOperator();
  if (Op->getNumParams() != 1 ||
      !Op->getParamDecl(0)->getType()->isIntegerType() ||
      !Op->getReturnType()->isVoidType()) {
    error(Loc, "expected a void callback taking one integer by value");
    return;
  }
  // Use the callback parameter itself as storage for the protected loan in
  // this frame. It isn't a variable in the calling function.
  Slot Witness{Callback, nullptr};
  if (Slots.count(Witness)) {
    error(Loc, "recursive callback contract");
    return;
  }
  Slots[Witness] = Protected;
  llvm::scope_exit Exit([&] { Slots.erase(Witness); });
  repeat(Loc, [&] {
    contextual(Op, Call, {Value{}}, &Closure);
    if (auto Kill = Slots.at(Witness).Dead; Kill.isValid() && !Failed) {
      error(Loc, "callback may invalidate the protected sequence");
      S.Diag(Kill, diag::note_place_set) << "dependency invalidated here";
      return;
    }
    use(Slots.at(Witness), Loc);
  });
}

// Analyze a small void algorithm in the caller's state. Reference parameters
// and lambda captures designate the caller's slots. Kills must reach both the
// next iteration of the algorithm and the caller's continuation.
void Checker::contextual(const FunctionDecl *F, const CallExpr *E,
                         ArrayRef<Value> Args, const Value *Closure) {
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
    if (Slots.count({P, nullptr}) || Aliases.count(P)) {
      error(Loc, "recursive contextual call");
      return;
    }
    if (T->isReferenceType() && T.getNonReferenceType()->isArithmeticType() &&
        !Args[I].Sources.empty()) {
      Slots[{P, nullptr}] = Args[I];
    } else if (T->isReferenceType()) {
      Slot D = slot(E->getArg(I + Offset));
      if (!supportedHandle(T) || !D.first || !Slots.count(D)) {
        error(Loc, "expected a single tracked handle slot");
        return;
      }
      Aliases[P] = D;
    } else if (supportedHandle(T) || Args[I].Callback)
      Slots[{P, nullptr}] = Args[I];
    else if (!T->isIntegerType()) {
      error(Loc, "unsupported contextual argument");
      return;
    }
  }
  // A returned lambda's lexical parameters are not in the caller's frame.
  SmallVector<Slot, 2> Bound;
  if (Closure && !Closure->Captures.empty()) {
    unsigned I = 0;
    for (auto &C : Closure->Callback->captures()) {
      Slot Key{captureRoot(C), nullptr};
      if (Slots.try_emplace(Key, Closure->Captures[I++]).second)
        Bound.push_back(Key);
    }
  }
  Calls.push_back(Loc);
  statement(F->getBody());
  Calls.pop_back();
  for (auto Key : Bound)
    Slots.erase(Key);
  for (auto *P : F->parameters()) {
    Slots.erase({P, nullptr});
    Aliases.erase(P);
    expire(P, Loc);
  }
}

// Beyond individual modeled elements, admit aggregates of independent
// owners, but not aggregates hiding handles or overlapping storage.
bool Checker::supportedObject(QualType T) const {
  if (supportedElement(T) && canDestroy(T))
    return true;
  const auto *D = T->getAsCXXRecordDecl();
  if (!D || !D->hasDefinition() || D->isUnion() ||
      (!D->isAggregate() && !invariant(D->getDefinition())) ||
      D->getNumBases() || !canDestroy(T))
    return false;
  for (auto *F : D->fields())
    if (!F->getType()->isArithmeticType() && !owner(F->getType()))
      return false;
  return true;
}

bool Checker::declareOwners(const VarDecl *V) {
  auto Paths = productRegions(V->getType());
  if (Paths.empty() || !V->hasInit() || !supportedObject(V->getType()))
    return false;
  trackRegions(V, Paths);
  initProduct(Value(Place{V}), V->getInit());
  return true;
}

// Run the selected member constructors in order. A move can redirect (or
// kill) a loan in a sibling, whereas a copy preserves its original target.
void Checker::initProduct(const Value &Local, const Expr *Init) {
  auto Link = resolveInvariant(Init->getType());
  llvm::scope_exit Finish([&] {
    if (!Failed && Link)
      checkInvariant(Local.project(Link->Target), Local.project(Link->Source),
                     Init->getExprLoc());
  });
  Init = Init->IgnoreParens();
  if (auto *Clean = dyn_cast<ExprWithCleanups>(Init))
    Init = Clean->getSubExpr();
  if (auto *Temp = dyn_cast<CXXBindTemporaryExpr>(Init))
    Init = Temp->getSubExpr();
  if (isa<CallExpr>(Init) && Init->isPRValue()) {
    eval(Init, &Local);
    return;
  }
  auto *D = record(Init->getType());
  if (auto *List = dyn_cast<InitListExpr>(Init)) {
    if (List->getNumInits() !=
        std::distance(D->field_begin(), D->field_end())) {
      unsupported(List);
      return;
    }
    unsigned I = 0;
    for (auto *Field : D->fields()) {
      Value Site = Local.project(Projection(Field));
      eval(List->getInit(I++), &Site);
    }
    return;
  }
  auto *Build = dyn_cast<CXXConstructExpr>(Init);
  auto *Ctor = Build ? Build->getConstructor() : nullptr;
  if (Ctor && !Ctor->isDefaulted() && invariant(D)) {
    unsigned Before = Mutations;
    SmallVector<Value, 4> Args{Local};
    for (auto *A : Build->arguments())
      Args.push_back(eval(A));
    if (Mutations != Before)
      unsupported(Build);
    else if (!Failed)
      apply(Ctor, Args, Build->getExprLoc());
    return;
  }
  if (!Ctor || !Ctor->isDefaulted() ||
      Ctor->getNumCtorInitializers() !=
          std::distance(D->field_begin(), D->field_end())) {
    unsupported(Init);
    return;
  }
  if (Ctor->isDefaultConstructor() && !Build->getNumArgs()) {
    for (auto *Member : Ctor->inits()) {
      Value Site = Local.project(Projection(Member->getMember()));
      eval(Member->getInit(), &Site);
    }
    return;
  }
  if (!Ctor->isCopyOrMoveConstructor() || Build->getNumArgs() != 1) {
    unsupported(Init);
    return;
  }
  const Expr *Arg = Build->getArg(0)->IgnoreParenImpCasts();
  if (auto *Adapter = dyn_cast<CallExpr>(Arg);
      Adapter && referenceAdapter(Adapter))
    Arg = Adapter->getArg(0);
  Value Source = eval(Arg);
  for (auto *Member : Ctor->inits()) {
    auto *Field = Member->getMember();
    auto *Call = dyn_cast<CXXConstructExpr>(Member->getInit());
    if (!Field || !Call || !Call->getConstructor()->isCopyOrMoveConstructor() ||
        Call->getNumArgs() != 1 || Source.Sources.size() != 1) {
      unsupported(Init);
      break;
    }
    Value Site = Local.project(Projection(Field));
    apply(Call->getConstructor(), {Source.project(Projection(Field))},
          Build->getExprLoc(), nullptr, &Site);
    if (Failed)
      break;
  }
}

// A local product of borrows has no single origin. Copy the actual loans,
// not the lifetime of the aggregate, and keep siblings independently usable.
bool Checker::declareAggregate(const VarDecl *V) {
  QualType T = V->getType();
  auto *D = record(T);
  if (!D || handle(T) || region(T) || D->isUnion() || !D->isAggregate() ||
      !D->isTriviallyCopyable() || !D->hasTrivialDestructor() ||
      D->getNumBases())
    return false;
  auto IsDependency = [](const FieldDecl *F) {
    QualType T = F->getType();
    return T->isReferenceType() ? T.getNonReferenceType()->isIntegerType()
                                : supportedHandle(T);
  };
  if (!llvm::any_of(D->fields(), IsDependency))
    return false;
  auto *Init = V->getInit();
  if (auto *Clean = dyn_cast_or_null<ExprWithCleanups>(Init))
    Init = Clean->getSubExpr();
  auto *List = dyn_cast_or_null<InitListExpr>(Init);
  auto *Copy = dyn_cast_or_null<CXXConstructExpr>(Init);
  Slot Source;
  if (Copy && Copy->getConstructor()->isTrivial() &&
      Copy->getConstructor()->isCopyOrMoveConstructor() &&
      Copy->getNumArgs() == 1)
    Source = slot(Copy->getArg(0));
  if ((!List || List->getNumInits() !=
                    std::distance(D->field_begin(), D->field_end())) &&
      (!Source.first || Source.second)) {
    error(V->getLocation(), "unsupported aggregate dependency initialization");
    return true;
  }
  unsigned I = 0;
  for (auto *Field : D->fields()) {
    Value Loan;
    if (List)
      Loan = eval(List->getInit(I++));
    if (Field->getType()->isIntegerType())
      continue;
    if (!List) {
      if (auto Pos = Slots.find({Source.first, Field}); Pos != Slots.end()) {
        Loan = Pos->second;
        use(Loan, Init->getExprLoc());
      }
    }
    if (!IsDependency(Field) || Loan.empty()) {
      error(V->getLocation(), "cannot establish stored dependency");
      return true;
    }
    Slots[{V, Field}] = Loan;
  }
  expire(nullptr, V->getEndLoc());
  return true;
}

// Keep the handle in a returned product in the slot of its own field. The
// product isn't a handle, and its scalars don't depend on anything.
bool Checker::declareCarrier(const VarDecl *V) {
  auto *Field = carriedHandle(V->getType());
  auto *Init = V->getInit();
  if (auto *Clean = dyn_cast_or_null<ExprWithCleanups>(Init))
    Init = Clean->getSubExpr();
  if (!Field || !isa_and_nonnull<CallExpr>(Init))
    return false;
  Value Loan = eval(Init);
  if (Loan.empty())
    error(V->getLocation(), "cannot establish stored dependency");
  Slots[{V, Field}] = Loan;
  expire(nullptr, V->getEndLoc());
  return true;
}

void Checker::declare(const VarDecl *D) {
  if (Loop)
    Loop->Locals.push_back(D);
  QualType T = D->getType();
  if (!D->hasLocalStorage() || isa<DecompositionDecl>(D) ||
      D->hasAttr<CleanupAttr>() || (handle(T) && !supportedHandle(T))) {
    error(D->getLocation(), "unsupported storage");
    return;
  }
  if (!T->isReferenceType() && declareOwners(D)) {
    expire(nullptr, D->getEndLoc());
    return;
  }
  if (declareCarrier(D) || (!T->isReferenceType() && declareAggregate(D)))
    return;
  if (T->isReferenceType() && handle(T)) {
    Slot Target = D->hasInit() ? slot(D->getInit()) : Slot{};
    if (!Target.first && D->hasInit()) {
      // Check the call before using the returns_from(this) guarantee above. A
      // reference bound to ++i must follow later assignments to i.
      const Expr *Init = D->getInit()->IgnoreParenImpCasts();
      if (auto *Clean = dyn_cast<ExprWithCleanups>(Init))
        Init = Clean->getSubExpr()->IgnoreParenImpCasts();
      if (Init->isLValue() && isa<CallExpr>(Init)) {
        Value Loan = eval(Init);
        if (Failed)
          return;
        if (!Loan.Anchors.empty()) {
          Slots[{D, nullptr}] = Loan;
          expire(nullptr, D->getEndLoc());
          return;
        }
        if (auto *M = dyn_cast<CXXMemberCallExpr>(Init))
          Target = slot(M->getImplicitObjectArgument());
        else if (auto *Op = dyn_cast<CXXOperatorCallExpr>(Init))
          Target = slot(Op->getArg(0));
      }
    }
    if (!Target.first || !Slots.count(Target))
      error(D->getLocation(), "expected a single tracked handle slot");
    else
      Aliases[D] = Target;
    return;
  }
  Value Local(Place{D});
  if (!T->isReferenceType())
    trackContents(D, T);
  Value V = eval(D->getInit(), T->isReferenceType() ? nullptr : &Local);
  if (V.Callback && !T->isReferenceType() &&
      record(T) == V.Callback->getLambdaClass()) {
    if (V.Captures.size() != V.Callback->capture_size())
      error(D->getLocation(), "unsupported stored capture");
    Slots[{D, nullptr}] = V;
  } else if (T->isReferenceType() || handle(T)) {
    if (V.empty())
      error(D->getLocation(), "cannot establish dependency origin");
    // A declaration inside a loop or a contextual callee may execute again
    // with a different selection. Its AST identity is not a stable witness.
    if (!Loop && Calls.empty()) {
      // A copy preserves which alternatives were selected together, but
      // two components of one handle need not select the same sequence.
      if (V.Parts.empty() && !V.Selection &&
          (!V.hasUniquePath() || (T->isReferenceType() && region(T))))
        V.Selection.emplace(D, 0);
      for (unsigned I = 0; I != V.Parts.size(); ++I) {
        auto &Part = V.Parts[I];
        if (!Part.Selection && !Part.hasUniquePath())
          Part.Selection.emplace(D, I + 1);
      }
    }
    Slots[{D, nullptr}] = V;
  } else if (!supportedObject(T))
    error(D->getLocation(), "unsupported local object type");
  expire(nullptr, D->getEndLoc());
}

static void join(State &Into, const State &Other) {
  for (auto &[D, V] : Into.Loans)
    if (auto I = Other.Loans.find(D); I != Other.Loans.end())
      V.merge(I->second);
  for (auto &[D, Data] : Into.Collections)
    if (auto I = Other.Collections.find(D); I != Other.Collections.end())
      Data.merge(I->second);
}

void Checker::leave(const Stmt *St, SourceLocation End) {
  if (auto *DS = dyn_cast_or_null<DeclStmt>(St))
    for (auto *D : DS->decls())
      if (auto *V = dyn_cast<VarDecl>(D)) {
        expire(V, End);
        auto drop = [V](auto &Map) {
          for (auto I = Map.begin(); I != Map.end();)
            if (I->first.first == V)
              I = Map.erase(I);
            else
              ++I;
        };
        drop(Slots);
        drop(Memory.Collections);
        Aliases.erase(V);
      }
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
      leave(Child, Block->getRBracLoc());
    return FallsThrough;
  }
  if (auto *DS = dyn_cast<DeclStmt>(St)) {
    for (auto *D : DS->decls()) {
      if (auto *V = dyn_cast<VarDecl>(D))
        declare(V);
      else if (!isa<StaticAssertDecl>(D))
        unsupported(DS);
    }
    return true;
  }
  if (isa<BreakStmt>(St) && Loop) {
    // The break edge bypasses the increment and any later uses in the
    // body. Close its local lifetimes before merging into the loop exit.
    for (auto *D : Loop->Locals)
      expire(D, St->getBeginLoc());
    join(Loop->Exit, Memory);
    return false;
  }
  if (auto *R = dyn_cast<ReturnStmt>(St)) {
    QualType T = Function->getReturnType();
    if (R == CallbackResult) {
      eval(R->getRetValue());
      return false;
    }
    if (!Calls.empty())
      unsupported(St);
    else if (Spec.Infer && Spec.Infer->ReturnsCallable) {
      auto *Copy =
          dyn_cast<CXXConstructExpr>(R->getRetValue()->IgnoreParenImpCasts());
      if (!Copy || !Copy->getConstructor()->isTrivial() ||
          Copy->getNumArgs() != 1 ||
          slot(Copy->getArg(0)).first != Spec.Infer->Callable) {
        unsupported(St);
        return false;
      }
      eval(Copy);
    } else if (Spec.Infer && !Spec.Infer->ResultRegions.empty()) {
      checkOwnerResult(R->getRetValue(), R->getReturnLoc());
    } else if (handle(T) && T->isReferenceType() &&
               !(Spec.Infer && storedHandle(T))) {
      // Returning an equivalent value does not establish slot identity.
      const auto *Deref =
          dyn_cast<UnaryOperator>(R->getRetValue()->IgnoreParenImpCasts());
      if (!Deref || Deref->getOpcode() != UO_Deref ||
          !isa<CXXThisExpr>(Deref->getSubExpr()->IgnoreParenImpCasts()))
        error(R->getReturnLoc(), "expected a reference to *this");
      else
        eval(Deref);
    } else if (handle(T) || T->isReferenceType())
      checkResult(R->getRetValue(), R->getReturnLoc());
    else
      eval(R->getRetValue());
    checkExit(R->getReturnLoc(), true);
    return false;
  }
  if (auto *If = dyn_cast<IfStmt>(St)) {
    auto *Init = dyn_cast_or_null<DeclStmt>(If->getInit());
    bool TypeOnly = Init && llvm::all_of(Init->decls(), [](const Decl *D) {
                      return isa<TypedefNameDecl>(D);
                    });
    if ((If->getInit() && !TypeOnly) || If->getConditionVariable() ||
        If->isConsteval()) {
      unsupported(St);
      return false;
    }
    if (auto Arm = If->getNondiscardedCase(S.Context))
      return substatement(*Arm);
    statement(If->getCond());
    State Entry = Memory;
    bool Then = substatement(If->getThen());
    std::swap(Entry, Memory);
    bool Else = substatement(If->getElse());
    if (!Else)
      Memory = std::move(Entry);
    else if (Then)
      join(Memory, Entry);
    return Then || Else;
  }
  if (isa<WhileStmt, ForStmt, CXXForRangeStmt>(St)) {
    const Expr *Cond, *Inc = nullptr;
    const Stmt *Body, *LoopVar = nullptr;
    SmallVector<const Stmt *, 4> Init;
    if (auto *R = dyn_cast<CXXForRangeStmt>(St)) {
      Init = {R->getInit(), R->getRangeStmt(), R->getBeginStmt(),
              R->getEndStmt()};
      Cond = R->getCond();
      Inc = R->getInc();
      LoopVar = R->getLoopVarStmt();
      Body = R->getBody();
    } else if (auto *W = dyn_cast<WhileStmt>(St)) {
      if (W->getConditionVariable())
        unsupported(St);
      Cond = W->getCond();
      Body = W->getBody();
    } else {
      auto *F = cast<ForStmt>(St);
      Init.push_back(F->getInit());
      if (F->getConditionVariable())
        unsupported(St);
      Cond = F->getCond();
      Body = F->getBody();
      Inc = F->getInc();
    }
    for (auto *I : Init)
      statement(I);
    LoopFrame *Outer = Loop;
    llvm::scope_exit Exit([&] {
      Loop = Outer;
      for (auto *I : llvm::reverse(Init))
        leave(I, St->getEndLoc());
    });
    for (unsigned N = 0; N != 64 && !Failed; ++N) {
      State Header = Memory;
      statement(Cond);
      State After = Memory;
      LoopFrame Frame{After, {}};
      Loop = &Frame;
      statement(LoopVar);
      if (!substatement(Body)) {
        Memory = std::move(After);
        return true;
      }
      leave(LoopVar, Body->getEndLoc());
      statement(Inc);
      Loop = Outer;
      State Next = Header;
      join(Next, Memory);
      if (Next == Header) {
        Memory = std::move(After);
        return true;
      }
      Memory = std::move(Next);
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

void addContract(Sema &S, Contracts &Specs, const FunctionDecl *F) {
  if (F->isInvalidDecl() || !available(F))
    return;
  auto *A = F->getAttr<LifetimeCheckedAttr>();
  SourceLocation Loc = A ? A->getLocation() : F->getLocation();
  auto *First = F->getCanonicalDecl();
  auto *Interface = First->getAttr<LifetimeCheckedAttr>();
  bool External =
      Interface && Interface->getContract().starts_with("external ");
  if (External && First != F && !A)
    return; // the declaration already schedules the definition
  Contract C;
  // A conditional handle model outside its domain must not grant a
  // contract, nor should its instantiation break ordinary unchecked users.
  if (F->isTemplateInstantiation()) {
    auto Inactive = [](QualType T) {
      const auto *D = record(T);
      return D && D->hasAttr<LifetimeHandleAttr>() && !handle(T);
    };
    if ((isa<CXXMethodDecl>(F) && !cast<CXXMethodDecl>(F)->isStatic() &&
         Inactive(cast<CXXMethodDecl>(F)->getFunctionObjectParameterType())) ||
        llvm::any_of(F->parameters(),
                     [&](auto *P) { return Inactive(P->getType()); }))
      return;
  }
  // An inline method specialization can be instantiated independently in
  // multiple modules. Treat equivalent declarations as one checked entity.
  bool Redeclared =
      F->getPreviousDecl() || (!External && F != F->getMostRecentDecl());
  if (Redeclared && A && F->isTemplateInstantiation() && !External)
    Redeclared = llvm::any_of(F->redecls(), [A](const FunctionDecl *D) {
      auto *Other = D->getAttr<LifetimeCheckedAttr>();
      return !Other || Other->getContract() != A->getContract();
    });
  // A library template can opt into body inference only when called by
  // checked code. Its other specializations must remain usable as before.
  bool Lazy =
      A && A->getContract().trim() == "infer" && F->isTemplateInstantiation();
  auto *Ctor = dyn_cast<CXXConstructorDecl>(F);
  if (Ctor && Ctor->isDefaulted() && invariant(Ctor->getParent()))
    return; // Check the compiler-selected field operations at construction.
  if (Redeclared ||
      (External && llvm::any_of(F->redecls(),
                                [F](const FunctionDecl *D) {
                                  return D->hasAttr<AsmLabelAttr>() ||
                                         (D != F &&
                                          D->hasAttr<LifetimeCheckedAttr>());
                                })) ||
      F->isVariadic() ||
      (Ctor && !handle(Ctor->getFunctionObjectParameterType()) &&
       !scalarRecord(Ctor->getFunctionObjectParameterType()) &&
       !invariant(Ctor->getParent())) ||
      (isa<CXXMethodDecl>(F) && cast<CXXMethodDecl>(F)->isVirtual())) {
    if (!Lazy)
      S.Diag(Loc, diag::err_place_set) << "unsupported checked declaration";
    return;
  }
  if (A && A->getContract().trim() == "effects_of") {
    if (!projectCall(F, C.Project.emplace())) {
      // Unsupported template specializations remain usable by unchecked
      // callers, but do not acquire a contract.
      if (!F->isTemplateInstantiation())
        S.Diag(Loc, diag::err_place_set) << "expected a single forwarded call";
      return;
    }
    Specs.try_emplace(First, std::move(C));
    return;
  }
  if (A && !Lazy && (!C.parse(F, F) || C.Trusted)) {
    S.Diag(Loc, diag::err_place_set) << "invalid lifetime contract";
    return;
  }
  if (!C.External && !F->doesThisDeclarationHaveABody()) {
    S.Diag(Loc, diag::err_place_set)
        << "checked function requires a definition";
    return;
  }
  if (!A && C.closureFactory(F)) {
    Specs.try_emplace(First, std::move(C));
    return;
  }
  if ((!A || Lazy) && !C.deduce(F))
    C.Infer.reset();
  if (Lazy) {
    if (!C.Infer)
      return;
    C.Infer->OnDemand = true;
  }
  if (!C.Contextual) {
    // A by-value view can lend an iterator of a different handle type.
    // Require signature candidates only for fixed contracts. Inference
    // establishes and checks the actual origins at each return instead.
    if (!C.Infer)
      C.defaultResult(F);
    auto T = F->getReturnType();
    bool HasDependencies =
        (Ctor && handle(Ctor->getFunctionObjectParameterType())) ||
        T->isReferenceType() || handle(T);
    bool SelfRef = C.returnsSelf(F);
    if (llvm::any_of(F->parameters(), [&](const ParmVarDecl *P) {
          if ((C.Invoke && F->getParamDecl(C.Invoke->first.Param) == P) ||
              (C.Infer &&
               (C.Infer->Callable == P || C.Infer->OwnerParameter == P)))
            return false;
          QualType T = P->getType();
          return handle(T) ? !supportedHandle(T)
                           : !T->isReferenceType() && !T->isArithmeticType() &&
                                 !stateless(T);
        })) {
      if (!Lazy)
        S.Diag(Loc, diag::err_place_set) << "unsupported parameter type";
      return;
    }
    if (F->isDependentContext() || (C.namesHandleSlot(F) && !SelfRef) ||
        (handle(T) && !supportedHandle(T)) ||
        (!T->isVoidType() && !T->isArithmeticType() && !HasDependencies &&
         !(C.Infer && (C.Infer->ReturnsCallable ||
                       !C.Infer->ResultRegions.empty() || stateless(T)))) ||
        (T->isReferenceType() && !SelfRef && !(C.Infer && storedHandle(T)) &&
         !supportedReferent(T.getNonReferenceType()) &&
         !invariant(record(T))) ||
        (!C.Infer && HasDependencies != !C.From.empty())) {
      if (!Lazy)
        S.Diag(Loc, diag::err_place_set)
            << "unsupported result type or missing/misplaced 'from'";
      return;
    }
  }
  Specs.try_emplace(First, std::move(C));
}

void addContracts(Sema &S, Contracts &Specs) {
  for (unsigned I = 0; I != S.PlaceSetFunctions.size(); ++I)
    if (const auto *F = S.PlaceSetFunctions[I]; Specs.Seen.insert(F).second)
      addContract(S, Specs, F);
}

} // namespace

void clang::checkPlaceSetInvariant(Sema &S, const CXXRecordDecl *Record) {
  QualType T = S.Context.getCanonicalTagType(Record);
  if (auto *A = Record->getAttr<LifetimeDependsOnAttr>()) {
    unsigned I = 0;
    for (const auto *Name : A->places()) {
      if (regionName(Name->getName()) == "any" ||
          dependency(T, Name->getName()) != ++I) {
        S.Diag(A->getLocation(), diag::err_place_set)
            << "duplicate or reserved dependency name";
        break;
      }
    }
    if (Record->isUnion() || Record->hasAttr<LifetimeOwnsAttr>() ||
        Record->hasAttr<LifetimeRegionAttr>() ||
        Record->hasAttr<LifetimeRegionAliasAttr>())
      S.Diag(A->getLocation(), diag::err_place_set)
          << "cannot mix owned regions and named dependencies";
  }
  if (Record->hasAttr<LifetimeDependsOnAttr>() && handle(T))
    for (auto *Field : Record->fields())
      if (auto *A = Field->getAttr<LifetimePointsIntoAttr>())
        if (!Field->getType()->isPointerType() ||
            !dependency(T, A->getRegion()->getName()))
          S.Diag(A->getLocation(), diag::err_place_set)
              << "expected a pointer mapped to a dependency";
  if (auto *A = Record->getAttr<LifetimeSequenceAttr>())
    if (!sequencePart(T))
      S.Diag(A->getLocation(), diag::err_place_set)
          << "sequence must name a dependency";
  if (auto *A = invariant(Record))
    if (!resolveInvariant(T))
      S.Diag(A->getLocation(), diag::err_place_set)
          << "invalid storage invariant";
}

void Sema::CheckPlaceSetFunctions() {
  Contracts Specs;
  llvm::SmallPtrSet<const FunctionDecl *, 16> Checked;
  // Resolving an operation can instantiate templates, whose bodies have to be
  // checked in turn. Don't let them invalidate the traversal.
  while (!PlaceSetFunctions.empty()) {
    addContracts(*this, Specs);
    auto Scheduled = std::move(PlaceSetFunctions);
    PlaceSetFunctions.clear();
    for (auto *F : Scheduled) {
      auto *First = F->getCanonicalDecl();
      if (!Checked.insert(First).second)
        continue;
      auto I = Specs.find(First);
      if (I != Specs.end() && !I->second.Contextual && !I->second.Factory &&
          !I->second.Project && !(I->second.Infer && I->second.Infer->OnDemand))
        if (auto *Definition = F->getDefinition())
          Checker(*this, Specs, Definition, I->second).run();
    }
  }
}
