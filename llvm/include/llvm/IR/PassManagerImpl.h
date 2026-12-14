//===- PassManagerImpl.h - Pass management infrastructure -------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
/// \file
/// Provides implementations for PassManager and AnalysisManager template
/// methods. These classes should be explicitly instantiated for any IR unit,
/// and files doing the explicit instantiation should include this header.
///
//===----------------------------------------------------------------------===//

#ifndef LLVM_IR_PASSMANAGERIMPL_H
#define LLVM_IR_PASSMANAGERIMPL_H

#include "llvm/IR/Function.h"
#include "llvm/IR/PassInstrumentation.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/Compiler.h"
#include "llvm/Support/PrettyStackTrace.h"

namespace llvm {

template <typename IRUnitT, typename AnalysisManagerT, typename... ExtraArgTs>
PreservedAnalyses PassManager<IRUnitT, AnalysisManagerT, ExtraArgTs...>::run(
    IRUnitT &IR, AnalysisManagerT &AM, ExtraArgTs... ExtraArgs) {
  class StackTraceEntry : public PrettyStackTraceEntry {
    const PassInstrumentation &PI;
    IRUnitT &IR;
    PassConceptT *Pass = nullptr;

  public:
    explicit StackTraceEntry(const PassInstrumentation &PI, IRUnitT &IR)
        : PI(PI), IR(IR) {}

    void setPass(PassConceptT *P) { Pass = P; }

    void print(raw_ostream &OS) const override {
      OS << "Running pass \"";
      if (Pass)
        Pass->printPipeline(OS, [this](StringRef ClassName) {
          auto PassName = PI.getPassNameForClassName(ClassName);
          return PassName.empty() ? ClassName : PassName;
        });
      else
        OS << "unknown";
      OS << "\" on ";
      printIRUnitNameForStackTrace(OS, IR);
      OS << "\n";
    }
  };

  PreservedAnalyses PA = PreservedAnalyses::all();

  // Request PassInstrumentation from analysis manager, will use it to run
  // instrumenting callbacks for the passes later.
  // Here we use std::tuple wrapper over getResult which helps to extract
  // AnalysisManager's arguments out of the whole ExtraArgs set.
  PassInstrumentation PI =
      detail::getAnalysisResult<PassInstrumentationAnalysis>(
          AM, IR, std::tuple<ExtraArgTs...>(ExtraArgs...));

  StackTraceEntry Entry(PI, IR);
  for (auto &Pass : Passes) {
    Entry.setPass(&*Pass);

    // Check the PassInstrumentation's BeforePass callbacks before running the
    // pass, skip its execution completely if asked to (callback returns
    // false).
    if (!PI.runBeforePass<IRUnitT>(*Pass, IR))
      continue;

    PreservedAnalyses PassPA = Pass->run(IR, AM, ExtraArgs...);

    // Update the analysis manager as each pass runs and potentially
    // invalidates analyses.
    AM.invalidate(IR, PassPA);

    // Call onto PassInstrumentation's AfterPass callbacks immediately after
    // running the pass.
    PI.runAfterPass<IRUnitT>(*Pass, IR, PassPA);

    // Finally, intersect the preserved analyses to compute the aggregate
    // preserved set for this pass manager.
    PA.intersect(std::move(PassPA));
  }

  // Invalidation was handled after each pass in the above loop for the
  // current unit of IR. Therefore, the remaining analysis results in the
  // AnalysisManager are preserved. We mark this with a set so that we don't
  // need to inspect each one individually.
  PA.preserveSet<AllAnalysesOn<IRUnitT>>();

  return PA;
}

template <typename IRUnitT, typename... ExtraArgTs>
inline AnalysisManager<IRUnitT, ExtraArgTs...>::AnalysisManager() = default;

template <typename IRUnitT, typename... ExtraArgTs>
inline AnalysisManager<IRUnitT, ExtraArgTs...>::AnalysisManager(
    AnalysisManager &&Arg)
    : AnalysisPasses(std::move(Arg.AnalysisPasses)),
      AnalysisResultLists(std::move(Arg.AnalysisResultLists)) {
  Arg.LastIR = nullptr;
  Arg.LastResults = nullptr;
}

template <typename IRUnitT, typename... ExtraArgTs>
inline AnalysisManager<IRUnitT, ExtraArgTs...> &
AnalysisManager<IRUnitT, ExtraArgTs...>::operator=(AnalysisManager &&RHS) {
  AnalysisPasses = std::move(RHS.AnalysisPasses);
  AnalysisResultLists = std::move(RHS.AnalysisResultLists);
  LastIR = nullptr;
  LastResults = nullptr;
  RHS.LastIR = nullptr;
  RHS.LastResults = nullptr;
  return *this;
}

template <typename IRUnitT, typename... ExtraArgTs>
inline void
AnalysisManager<IRUnitT, ExtraArgTs...>::clear(IRUnitT &IR,
                                               llvm::StringRef Name) {
  if (auto *PI = getCachedResult<PassInstrumentationAnalysis>(IR))
    PI->runAnalysesCleared(Name);

  auto ResultsListI = AnalysisResultLists.find(&IR);
  if (ResultsListI == AnalysisResultLists.end())
    return;

  if (LastIR == &IR) {
    LastIR = nullptr;
    LastResults = nullptr;
  }
  // Destroy and erase the results associated with this IR.
  AnalysisResultLists.erase(ResultsListI);
}

template <typename IRUnitT, typename... ExtraArgTs>
inline typename AnalysisManager<IRUnitT, ExtraArgTs...>::ResultConceptT &
AnalysisManager<IRUnitT, ExtraArgTs...>::getResultImpl(
    AnalysisKey *ID, IRUnitT &IR, ExtraArgTs... ExtraArgs) {
  if (AnalysisResultListT *ResultsList = findResultList(IR)) {
    for (auto &IDAndResult : *ResultsList)
      if (IDAndResult.first == ID)
        return *IDAndResult.second;
  }

  // If we don't have a cached result for this IR unit, look up the pass and
  // run it to produce a result, which we then add to the cache.
  auto &P = this->lookUpPass(ID);

  PassInstrumentation PI;
  if (ID != PassInstrumentationAnalysis::ID()) {
    PI = getResult<PassInstrumentationAnalysis>(IR, ExtraArgs...);
    PI.runBeforeAnalysis(P, IR);
  }

  // Run the analysis first: running it can recursively cache another
  // result and rehash the map.
  auto Result = P.run(IR, *this, std::forward<ExtraArgTs>(ExtraArgs)...);
  ResultConceptT *ResultPtr = Result.get();
  AnalysisResultListT *ResultList = findResultList(IR);
  if (!ResultList) {
    ResultList = &AnalysisResultLists[&IR];
    LastIR = &IR;
    LastResults = ResultList;
  }
  ResultList->emplace_back(ID, std::move(Result));

  PI.runAfterAnalysis(P, IR);

  return *ResultPtr;
}

template <typename IRUnitT, typename... ExtraArgTs>
inline void AnalysisManager<IRUnitT, ExtraArgTs...>::invalidate(
    IRUnitT &IR, const PreservedAnalyses &PA) {
  // We're done if all analyses on this IR unit are preserved.
  if (PA.allAnalysesInSetPreserved<AllAnalysesOn<IRUnitT>>())
    return;

  AnalysisResultListT *ResultsListPtr = findResultList(IR);
  if (!ResultsListPtr)
    return;
  AnalysisResultListT &ResultsList = *ResultsListPtr;

  // Track whether each result is invalidated, by its index in ResultsList. The
  // Invalidator lets results recursively query their dependencies.
  using ResultState = typename Invalidator::ResultState;
  SmallVector<ResultState, 32> States(ResultsList.size(), ResultState::Unknown);
  Invalidator Inv(IR, ResultsList, States);
  bool AnyInvalidated = false;
  for (size_t Idx = 0, E = ResultsList.size(); Idx != E; ++Idx)
    AnyInvalidated |= Inv.invalidateResult(Idx, PA);

  // Now erase the results that were marked above as invalidated.
  if (AnyInvalidated) {
    auto *PI = getCachedResult<PassInstrumentationAnalysis>(IR);
    size_t WriteIdx = 0;
    for (size_t ReadIdx = 0, E = ResultsList.size(); ReadIdx < E; ++ReadIdx) {
      if (States[ReadIdx] != ResultState::Invalid) {
        if (WriteIdx != ReadIdx)
          ResultsList[WriteIdx] = std::move(ResultsList[ReadIdx]);
        ++WriteIdx;
        continue;
      }

      AnalysisKey *ID = ResultsList[ReadIdx].first;
      if (PI)
        PI->runAnalysisInvalidated(this->lookUpPass(ID), IR);
    }
    ResultsList.resize(WriteIdx);
  }

  if (ResultsList.empty()) {
    LastIR = nullptr;
    LastResults = nullptr;
    AnalysisResultLists.erase(&IR);
  }
}
} // end namespace llvm

#endif // LLVM_IR_PASSMANAGERIMPL_H
