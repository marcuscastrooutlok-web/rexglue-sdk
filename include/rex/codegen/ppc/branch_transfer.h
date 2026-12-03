/**
 * @file        rex/codegen/ppc/branch_transfer.h
 * @brief       Minimal architectural result for a PPC branch transfer.
 *
 * This is an isolated model for codegen experiments. It is not wired into
 * FunctionNode, generated functions, or the runtime dispatcher.
 */
#pragma once

#include <cstdint>

namespace rex::codegen::ppc {

/// Result of evaluating a direct PPC branch instruction.
struct BranchTransfer {
  uint32_t nextPc = 0;
  bool writesLr = false;
  uint32_t lrValue = 0;
};

/// Evaluate the architectural control-flow effect of b/bc.
///
/// The caller supplies the already evaluated condition for bc. LK updates LR
/// to CIA+4 independently of whether a conditional branch is taken. An
/// untaken branch continues at CIA+4; a taken branch transfers to target.
/// Arithmetic intentionally uses uint32_t PPC address wraparound.
constexpr BranchTransfer EvaluateBranchTransfer(
                                                uint32_t cia, uint32_t target, bool link,
                                                bool conditional, bool conditionTaken) {
  const uint32_t fallthrough = cia + 4;
  BranchTransfer result;
  result.nextPc = conditional && !conditionTaken ? fallthrough : target;
  result.writesLr = link;
  result.lrValue = link ? fallthrough : 0;
  return result;
}

}  // namespace rex::codegen::ppc
