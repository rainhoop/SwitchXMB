#pragma once

// Inside the life of such an object the memory this thread asks for goes to the
// start of the heap, next to the small allocations: what the graphics chip draws
// into all the time. Pictures that come and go stay apart (memory_switch.cpp).
struct LastingMemory {
  LastingMemory() { ++depth; }
  ~LastingMemory() { --depth; }
  LastingMemory(const LastingMemory&) = delete;
  LastingMemory& operator=(const LastingMemory&) = delete;
  static inline thread_local int depth = 0;
};
