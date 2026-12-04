#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <utility>

// Runs work on items that arrive from several threads in any order: one at a time, skipping to
// the newest.
//
//   producers:  gate.offer(seq, std::move(item));   // any thread; seq > 0, larger = newer
//
// Guarantees: work never runs on two items at once; an item older than the last one taken is
// dropped; of several waiting items only the newest runs; offer() never waits for work, since a
// thread that finds work running just leaves its item for that thread, which runs it on its way
// out. The lock is not held while work runs, so work may offer() to the same gate. If work
// throws, the exception leaves offer() and the gate stays usable.
template <typename T> class NewestAnalysisGate
{
public:
  explicit NewestAnalysisGate(std::function<void(T &)> work) : m_work(std::move(work))
  {
  }

  void offer(uint64_t seq, T item)
  {
    {
      std::lock_guard<std::mutex> lock(m_lock);
      if (seq <= m_last_taken || (m_waiting && seq <= m_waiting_seq))
        return;
      m_waiting = std::move(item);
      m_waiting_seq = seq;
      if (m_running)
        return;
      m_running = true;
    }

    while (true)
    {
      T next;
      {
        std::lock_guard<std::mutex> lock(m_lock);
        if (!m_waiting)
        {
          m_running = false;
          return;
        }
        next = std::move(*m_waiting);
        m_waiting.reset();
        m_last_taken = m_waiting_seq;
      }

      try
      {
        m_work(next);
      }
      catch (...)
      {
        std::lock_guard<std::mutex> lock(m_lock);
        m_running = false;
        throw;
      }
    }
  }

private:
  std::function<void(T &)> m_work;
  std::mutex m_lock;
  std::optional<T> m_waiting;
  uint64_t m_waiting_seq = 0;
  uint64_t m_last_taken = 0;
  bool m_running = false;
};
