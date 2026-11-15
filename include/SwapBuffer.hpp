#pragma once

#include <atomic>
#include <mutex>
#include <utility>

// Hands the latest value from a producer thread to one consumer thread without the consumer
// ever blocking on the producer's work.
//
//   producer:  buffer.publish(std::move(value));
//   consumer:  buffer.takeLatest();   // once per frame
//              use(buffer.front());
//
// publish() may be called from any thread; a value published before the consumer took the
// previous one replaces it. takeLatest() and front() belong to the single consumer thread:
// front() is read without a lock, so it is only stable between that thread's own takeLatest()
// calls.
template <typename T> class SwapBuffer
{
public:
  void publish(T value)
  {
    {
      std::lock_guard<std::mutex> lock(m_lock);
      m_back = std::move(value);
    }
    m_ready = true;
  }

  // Moves the most recently published value to the front. Returns false, leaving the front
  // as it was, when nothing has been published since the last call.
  bool takeLatest()
  {
    if (!m_ready.exchange(false))
      return false;

    std::lock_guard<std::mutex> lock(m_lock);
    using std::swap;
    swap(m_front, m_back);
    return true;
  }

  T &front()
  {
    return m_front;
  }
  const T &front() const
  {
    return m_front;
  }

private:
  T m_front;
  T m_back;
  std::mutex m_lock;
  std::atomic<bool> m_ready{false};
};
