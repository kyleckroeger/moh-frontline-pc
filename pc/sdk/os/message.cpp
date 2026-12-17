// OSMessageQueue, following the SDK's OSMessage.c. The SDK stores each message
// as 32 bits in the game's msgArray; here messages are full pointers kept on
// the PC side, so neither the queue nor the array the game passed is touched.

#include "os_internal.hpp"

#include <unordered_map>

using namespace pc::os;

namespace {

struct MessageQueue {
  WaitQueue send;
  WaitQueue receive;
  std::vector<OSMessage> ring;
  s32 first = 0;
  s32 used = 0;
};

// Guarded by System::lock. A queue the game never initialized holds nothing
// and has no room, like a zeroed OSMessageQueue.
std::unordered_map<OSMessageQueue*, MessageQueue>& queues() {
  static auto* q = new std::unordered_map<OSMessageQueue*, MessageQueue>;
  return *q;
}

s32 capacity(const MessageQueue& q) { return static_cast<s32>(q.ring.size()); }

}  // namespace

extern "C" void OSInitMessageQueue(OSMessageQueue* mq, OSMessage* /*msgArray*/, s32 msgCount) {
  Lock lk = enter("OSInitMessageQueue");
  MessageQueue& q = queues()[mq];
  q = {};
  q.ring.assign(msgCount > 0 ? msgCount : 0, nullptr);
  safePoint(lk);
}

extern "C" BOOL OSSendMessage(OSMessageQueue* mq, OSMessage msg, s32 flags) {
  Lock lk = enter("OSSendMessage");
  MessageQueue& q = queues()[mq];
  while (capacity(q) <= q.used) {
    if (!blocks(flags)) {
      safePoint(lk);
      return FALSE;
    }
    sleepOn(lk, q.send);
  }
  q.ring[(q.first + q.used) % capacity(q)] = msg;
  ++q.used;
  wakeAll(q.receive);
  reschedule(lk);
  safePoint(lk);
  return TRUE;
}

extern "C" BOOL OSReceiveMessage(OSMessageQueue* mq, OSMessage* msg, s32 flags) {
  Lock lk = enter("OSReceiveMessage");
  MessageQueue& q = queues()[mq];
  while (q.used == 0) {
    if (!blocks(flags)) {
      safePoint(lk);
      return FALSE;
    }
    sleepOn(lk, q.receive);
  }
  if (msg != nullptr) {
    *msg = q.ring[q.first];
  }
  q.first = (q.first + 1) % capacity(q);
  --q.used;
  wakeAll(q.send);
  reschedule(lk);
  safePoint(lk);
  return TRUE;
}
