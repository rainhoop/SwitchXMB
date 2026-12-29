#pragma once

#include <switch.h>

#include <initializer_list>

// The time service has room for a few programs at once, all of them together:
// 2116-0801 when it is full. timeInitialize() takes six places and keeps them, so
// here only what is needed is opened, and closed again at once. The functions of
// libnx work with it: these are its own sessions.
namespace xmb {

class ClockDoor {
 public:
  enum Part : u32 { kUser = 0, kZone = 3, kLocal = 4 };  // commands of the service

  // "time:u" reads, "time:a" changes as well.
  explicit ClockDoor(Part first, int second = -1, const char* service = "time:u", int tries = 5) {
    mutexLock(&lock_);
    for (int n = 0; n < tries; ++n) {
      if (n > 0) svcSleepThread(20'000'000);
      result_ = smGetService(timeGetServiceSession(), service);
      if (R_SUCCEEDED(result_)) result_ = open(first);
      if (R_SUCCEEDED(result_) && second >= 0) result_ = open(static_cast<Part>(second));
      if (R_SUCCEEDED(result_)) break;
      close();
    }
  }
  ~ClockDoor() {
    close();
    mutexUnlock(&lock_);
  }
  ClockDoor(const ClockDoor&) = delete;
  ClockDoor& operator=(const ClockDoor&) = delete;

  Result result() const { return result_; }

 private:
  static Service* session(Part part) {
    return part == kZone ? timeGetServiceSession_TimeZoneService()
                         : timeGetServiceSession_SystemClock(part == kLocal ? TimeType_LocalSystemClock : TimeType_UserSystemClock);
  }
  static Result open(Part part) {
    return serviceDispatch(timeGetServiceSession(), part, .out_num_objects = 1, .out_objects = session(part));
  }
  static void close() {
    for (const Part part : {kUser, kZone, kLocal}) serviceClose(session(part));
    serviceClose(timeGetServiceSession());
  }

  inline static Mutex lock_{};
  Result result_ = 0;
};

}  // namespace xmb
