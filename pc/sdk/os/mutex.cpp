// OSMutex, following the SDK's OSMutex.c: recursive, with priority inheritance
// through __OSPromoteThread. State lives in System::mutexes, keyed by the game's
// OSMutex address. A mutex the game never initialized starts unlocked, as a
// zeroed OSMutex does on the GameCube.

#include "os_internal.hpp"

#include <algorithm>

namespace pc::os {

void unlockAllMutexes(Thread* t) {
  for (Mutex* m : t->owned) {
    m->count = 0;
    m->owner = nullptr;
    wakeAll(m->waiters);
  }
  t->owned.clear();
}

}  // namespace pc::os

using namespace pc::os;

namespace {
void release(Thread* owner, Mutex& m) {
  owner->owned.erase(std::find(owner->owned.begin(), owner->owned.end(), &m));
  m.owner = nullptr;
  m.count = 0;
}
}  // namespace

extern "C" void OSInitMutex(OSMutex* mutex) {
  Lock lk = enter("OSInitMutex");
  Mutex& m = sys().mutexes[mutex];
  if (m.owner != nullptr) {
    release(m.owner, m);
  }
  m = {};
  safePoint(lk);
}

extern "C" void OSLockMutex(OSMutex* mutex) {
  Lock lk = enter("OSLockMutex");
  System& s = sys();
  Thread* self = s.current;
  Mutex& m = s.mutexes[mutex];
  for (;;) {
    if (m.owner == nullptr) {
      m.owner = self;
      ++m.count;
      self->owned.push_back(&m);
      break;
    }
    if (m.owner == self) {
      ++m.count;
      break;
    }
    self->waitingFor = &m;
    promote(m.owner, self->priority);
    sleepOn(lk, m.waiters);
    self->waitingFor = nullptr;
  }
  safePoint(lk);
}

extern "C" void OSUnlockMutex(OSMutex* mutex) {
  Lock lk = enter("OSUnlockMutex");
  System& s = sys();
  Thread* self = s.current;
  Mutex& m = s.mutexes[mutex];
  if (m.owner != self) {
    fatal("OSUnlockMutex: thread %p doesn't own mutex %p", static_cast<void*>(self->handle),
          static_cast<void*>(mutex));
  }
  if (--m.count == 0) {
    release(self, m);
    if (self->priority < self->base) {
      self->priority = effectivePriority(self);
    }
    wakeAll(m.waiters);
    reschedule(lk);
  }
  safePoint(lk);
}
