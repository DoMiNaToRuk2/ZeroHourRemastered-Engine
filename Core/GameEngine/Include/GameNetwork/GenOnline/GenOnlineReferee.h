#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <set>
#include <vector>

namespace GenOnlineReferee
{

inline int64_t NowMs()
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Only new gameplay frames reset the clock, not keepalives or retransmissions.
class Participation
{
public:
	void Start(int64_t now)
	{
		if (!m_started)
		{
			m_started = true;
			m_lastMs = now;
		}
	}

	void NoteFrame(uint32_t frame)
	{
		m_frames.insert(frame);
		if (m_frames.size() > 256)
			m_frames.erase(m_frames.begin());
	}

	bool Covers(uint32_t frame) const { return m_frames.contains(frame); }

	void ConfirmCurrentFrame(int64_t now) { Start(now); m_lastMs = now; }

	void ObserveFrame(uint32_t frame, int64_t now)
	{
		NoteFrame(frame);
		Start(now);
		if (!m_hasFrame || frame > m_frame)
		{
			m_hasFrame = true;
			m_frame = frame;
			m_lastMs = now;
		}
	}

	int64_t SilentMs(int64_t now) const
	{
		return m_started ? (std::max)(int64_t(0), now - m_lastMs) : 0;
	}

	bool CanRemove(int64_t now) const { return m_started && SilentMs(now) >= 60000; }

private:
	std::set<uint32_t> m_frames;
	bool m_started = false;
	bool m_hasFrame = false;
	uint32_t m_frame = 0;
	int64_t m_lastMs = 0;
};

// Orders survive a service outage, but a missing reply permits the timed fallback.
class OrderBook
{
public:
	void Begin(uint64_t match)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (match != m_match)
		{
			m_match = match;
			m_removed.clear();
			m_replied = false;
		}
	}

	bool Apply(uint64_t match, const std::vector<int64_t>& removed, int64_t now)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (match == 0 || match != m_match || std::any_of(removed.begin(), removed.end(), [](int64_t id) { return id <= 0; }))
		{
			return false;
		}
		m_removed.insert(removed.begin(), removed.end());
		m_replied = true;
		m_replyMs = now;
		return true;
	}

	bool HasOrder(uint64_t match, int64_t user) const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return match != 0 && match == m_match && m_removed.contains(user);
	}

	bool Available(uint64_t match, int64_t now) const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return match != 0 && match == m_match && m_replied && now >= m_replyMs && now - m_replyMs <= 5000;
	}

private:
	mutable std::mutex m_mutex;
	uint64_t m_match = 0;
	bool m_replied = false;
	int64_t m_replyMs = 0;
	std::set<int64_t> m_removed;
};

inline OrderBook& Orders()
{
	static OrderBook orders;
	return orders;
}

}
