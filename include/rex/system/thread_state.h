#pragma once
/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <cassert>
#include <string>
#include <vector>

#include <rex/memory.h>
#include <rex/ppc/context.h>

namespace rex::runtime {

// One guest execution activation. The frame owns architectural state; the
// legacy ThreadState context remains stable for kernel/thread bookkeeping.
struct PPCExecutionFrame {
  ::PPCContext context{};
  uint32_t guest_pc = 0;
};

class PPCExecutionFrameScope;

class ThreadState {
 public:
  // rexglue constructor - takes Memory directly, no Processor needed (maybe add later)
  ThreadState(uint32_t thread_id, uint32_t stack_base, uint32_t pcr_address,
              memory::Memory* memory);
  ~ThreadState();

  memory::Memory* memory() const { return memory_; }
  ::PPCContext* context() const { return context_; }
  PPCExecutionFrame* active_frame() const {
    return execution_frames_.empty() ? nullptr : execution_frames_.back();
  }
  ::PPCContext* active_context() const {
    auto* frame = active_frame();
    return frame ? &frame->context : nullptr;
  }
  uint32_t thread_id() const { return thread_id_; }

  static void Bind(ThreadState* thread_state);
  static ThreadState* Get();
  static uint32_t GetThreadID();

 private:
  friend class PPCExecutionFrameScope;
  void PushExecutionFrame(PPCExecutionFrame* frame);
  void PopExecutionFrame(PPCExecutionFrame* frame);

  memory::Memory* memory_;

  uint32_t pcr_address_ = 0;
  uint32_t thread_id_ = 0;

  // NOTE: must be 64b aligned for SSE ops.
  alignas(64)::PPCContext context_storage_{};
  ::PPCContext* context_ = &context_storage_;
  std::vector<PPCExecutionFrame*> execution_frames_;
};

// Activates a guest frame for the lexical scope and restores its parent on
// destruction. Frames are caller-owned and must outlive this scope.
class PPCExecutionFrameScope {
 public:
  PPCExecutionFrameScope(ThreadState* thread_state, PPCExecutionFrame* frame);
  ~PPCExecutionFrameScope();

  PPCExecutionFrameScope(const PPCExecutionFrameScope&) = delete;
  PPCExecutionFrameScope& operator=(const PPCExecutionFrameScope&) = delete;

 private:
  ThreadState* thread_state_;
  PPCExecutionFrame* frame_;
};

// Thread-safe accessors for current thread's PPC context and kernel state.
// Require ThreadState::Bind() to have been called on the current thread.
inline PPCContext* current_ppc_context() {
  auto* ts = ThreadState::Get();
  assert(ts && "current_ppc_context() called without bound ThreadState");
  return ts->context();
}

// Returns the top guest frame context for the currently bound thread, or
// nullptr when execution is outside a PPC frame. Does not change the legacy
// current_ppc_context() contract below.
inline PPCContext* active_ppc_context() {
  auto* ts = ThreadState::Get();
  return ts ? ts->active_context() : nullptr;
}

}  // namespace rex::runtime

// Forward declaration in correct namespace
namespace rex::system {
class KernelState;
KernelState* kernel_state();
}  // namespace rex::system

namespace rex::runtime {

inline rex::system::KernelState* current_kernel_state() {
  return rex::system::kernel_state();
}

}  // namespace rex::runtime
