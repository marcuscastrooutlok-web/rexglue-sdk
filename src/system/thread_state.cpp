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

#include <cstdlib>

#include <rex/assert.h>
#include <rex/kernel.h>
#include <rex/logging.h>
#include <rex/system/thread_state.h>
#include <rex/thread.h>

namespace rex::runtime {

thread_local ThreadState* thread_state_ = nullptr;

ThreadState::ThreadState(uint32_t thread_id, uint32_t stack_base, uint32_t pcr_address,
                         memory::Memory* memory)
    : memory_(memory), pcr_address_(pcr_address), thread_id_(thread_id) {
  if (thread_id_ == UINT_MAX) {
    // System thread. Assign the system thread ID with a high bit
    // set so people know what's up.
    uint32_t system_thread_handle = rex::thread::current_thread_system_id();
    thread_id_ = 0x80000000 | system_thread_handle;
  }

  // Set initial registers
  context_->r1.u64 = stack_base;    // Stack pointer
  context_->r13.u64 = pcr_address;  // PCR address

  // Note(tomc): the rexglue abi passes memory base via 'base' parameter to each function call,
  // so we don't need to store it in the context like JIT did.
}

ThreadState::~ThreadState() {
  assert(execution_frames_.empty() && "ThreadState destroyed with active PPC frames");
  if (thread_state_ == this) {
    thread_state_ = nullptr;
  }
}

void ThreadState::PushExecutionFrame(PPCExecutionFrame* frame) {
  assert(frame && "cannot activate a null PPC execution frame");
  execution_frames_.push_back(frame);
}

void ThreadState::PopExecutionFrame(PPCExecutionFrame* frame) {
  assert(!execution_frames_.empty() && execution_frames_.back() == frame &&
         "PPC execution frames must be popped in LIFO order");
  execution_frames_.pop_back();
}

PPCExecutionFrameScope::PPCExecutionFrameScope(ThreadState* thread_state,
                                               PPCExecutionFrame* frame)
    : thread_state_(thread_state), frame_(frame) {
  assert(thread_state_ && "PPC execution frame requires a ThreadState");
  thread_state_->PushExecutionFrame(frame_);
}

PPCExecutionFrameScope::~PPCExecutionFrameScope() {
  thread_state_->PopExecutionFrame(frame_);
}

void ThreadState::Bind(ThreadState* thread_state) {
  thread_state_ = thread_state;
}

ThreadState* ThreadState::Get() {
  return thread_state_;
}

uint32_t ThreadState::GetThreadID() {
  auto* thread_state = Get();
  return thread_state ? thread_state->thread_id_ : 0xFFFFFFFF;
}

}  // namespace rex::runtime
