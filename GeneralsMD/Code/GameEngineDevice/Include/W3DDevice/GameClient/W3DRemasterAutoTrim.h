// 0 Hour Remastered (smooth track): RemasterAutoTrim - "keep the frame rate smooth (trim effects when busy)".
// The pure decision part: given each drawn frame's length it says when to drop one more step of the client's visual extras
// and when to bring one back. No engine types, so the offline self-test compiles it alone. Drawing only: the level is read by
// renderer set-up code and client effects, never by game logic, never saved, never sent.
#pragma once

#include <algorithm>

namespace RemasterAutoTrim
{
	// perffix (weak PCs, 2026-12-16): levels 5..8 take out the big costs (render scale, occlusion, water shading, TAA, the
	// shadow map below 2048); level 2 also gives the shadows simple edges. A fast GPU never trims, so its picture is unchanged.
	enum { MAX_LEVEL = 8 };
	const float DEFAULT_TARGET_FPS = 55.0f;	///< slower than this for TRIM_SECONDS = one step down
	const float TRIM_SECONDS = 1.0f;
	const float TRIM_SECONDS_FAST = 0.5f;	///< perffix: below half the target a step goes after this (8 steps take seconds, not half a minute)
	const float SETTLE_SECONDS = 0.5f;	///< after a change the next second starts counting only after this
	const float RESTORE_SECONDS = 3.0f;	///< comfortably fast for this long = one step back (doubles when a restore did not hold)
	const float RESTORE_SECONDS_MAX = 60.0f;
	const float HITCH_SECONDS = 0.25f;	///< a frame longer than this is a load or a one-off stall: trimming cannot help it, not counted...
	const float HITCH_EMA_FACTOR = 3.0f;	///< perffix: ...unless it is no longer than this x the smoothed frame (a steady 3 fps is not a hitch)
	const int HITCH_RUN = 3;	///< perffix: ...or the HITCH_RUN-th long frame in a row (the first frames of a game already that slow)
	const int MEDIAN_FRAMES = 31;	///< a frame counts as at most twice the middle one of the last so many, so a few freezes of any length do not trim
	const float STALL_SECONDS = 1.0f;	///< perffix: a frame longer than this is never counted (a load, a window drag)

	struct Controller
	{
		float targetFps, restoreFps;
		float ema;	///< the smoothed frame length in seconds (0 = no frame yet)
		float slow, fast;	///< seconds spent below the target / above the restore rate in a row
		float restoreWait;	///< how long it must stay fast before one step comes back
		float sinceRestore;	///< seconds since the last step came back
		float calm;	///< seconds at level 0 without a trim
		int level, trims, restores;
		float recent[MEDIAN_FRAMES];	///< the last frame lengths (a ring)
		int recentCount;	///< frames ever put in there
		int longRun;	///< perffix: long frames (over HITCH_SECONDS) in a row
		bool counted;	///< perffix: the last frame given to step() was counted

		/// target: frames per second wanted (0 = the default 55); cap: the frame-rate limit in use (0 = none)
		void reset(float target, float cap)
		{
			targetFps = target > 0.0f ? target : DEFAULT_TARGET_FPS;
			if (cap > 0.0f && cap * 0.92f < targetFps)
				targetFps = cap * 0.92f;	// a 30 fps cap must not read as "always too slow"
			restoreFps = targetFps * 1.06f;
			if (cap > 0.0f && restoreFps > cap * 0.985f)
				restoreFps = cap * 0.985f;
			ema = 0.0f;
			slow = fast = calm = 0.0f;
			restoreWait = RESTORE_SECONDS;
			sinceRestore = 1000.0f;
			level = trims = restores = 0;
			longRun = 0;
			recentCount = 0;
			counted = false;
		}

		/// perffix: whether a frame of dt seconds counts. Before 2026-12-16 every frame over HITCH_SECONDS was skipped, so a GPU
		/// at 3-4 fps never trimmed (Remastered at 1600x900 on an integrated GPU stayed at level 1 at 3 fps).
		bool counts(float dt)
		{
			if (!(dt > 0.0f) || dt > STALL_SECONDS)
			{
				longRun = 0;
				return false;
			}
			if (dt <= HITCH_SECONDS)
			{
				longRun = 0;
				return true;
			}
			++longRun;
			if (ema > 0.0f && dt <= ema * HITCH_EMA_FACTOR)
				return true;
			return longRun >= HITCH_RUN;
		}

		/// The frame's length, but at most twice the usual one just now. A low frame rate makes every frame long, so it is
		/// the usual one within half the ring's length and counts in full; a freeze is one long frame between short ones.
		float withoutFreeze(float dt)
		{
			recent[recentCount++ % MEDIAN_FRAMES] = dt;
			if (recentCount >= 2 * MEDIAN_FRAMES)
				recentCount -= MEDIAN_FRAMES;
			const int n = recentCount < MEDIAN_FRAMES ? recentCount : MEDIAN_FRAMES;
			if (n < 5)
				return dt < 1.0f / targetFps ? dt : 1.0f / targetFps;	// too few to tell
			float sorted[MEDIAN_FRAMES];
			std::copy(recent, recent + n, sorted);
			std::nth_element(sorted, sorted + n / 2, sorted + n);
			return dt < 2.0f * sorted[n / 2] ? dt : 2.0f * sorted[n / 2];
		}

		float fps() const { return ema > 0.0f ? 1.0f / ema : 0.0f; }

		/// One drawn frame of dt seconds. Returns +1 when one more step was trimmed, -1 when one came back, else 0.
		int step(float dt)
		{
			counted = counts(dt);
			if (!counted)
				return 0;
			dt = withoutFreeze(dt);
			if (ema <= 0.0f)
				ema = dt;
			else
				ema += (dt - ema) * (dt / (0.25f + dt));	// about a quarter of a second of memory
			if (sinceRestore < 1000.0f)
				sinceRestore += dt;
			const float now = 1.0f / ema;
			if (now < targetFps)
			{
				slow += dt;
				fast = 0.0f;
				calm = 0.0f;
			}
			else
			{
				if (slow > 0.0f)
					slow = 0.0f;
				else if (slow < 0.0f)
					slow = slow + dt > 0.0f ? 0.0f : slow + dt;
				fast = now >= restoreFps ? fast + dt : 0.0f;
			}
			if (slow >= (now < targetFps * 0.5f ? TRIM_SECONDS_FAST : TRIM_SECONDS))
			{
				if (level >= MAX_LEVEL)
				{
					slow = TRIM_SECONDS_FAST;	// nothing left to drop
					return 0;
				}
				++level;
				++trims;
				slow = -SETTLE_SECONDS;
				fast = 0.0f;
				if (sinceRestore < 10.0f)
				{
					// the step that came back did not hold: wait twice as long before trying again (no flip-flopping)
					restoreWait = restoreWait * 2.0f > RESTORE_SECONDS_MAX ? RESTORE_SECONDS_MAX : restoreWait * 2.0f;
				}
				return 1;
			}
			if (level > 0 && fast >= restoreWait)
			{
				--level;
				++restores;
				fast = 0.0f;
				slow = -SETTLE_SECONDS;
				sinceRestore = 0.0f;
				return -1;
			}
			if (level == 0)
			{
				calm += dt;
				if (calm > 60.0f)
					restoreWait = RESTORE_SECONDS;	// a calm minute: forget the earlier back-off
			}
			return 0;
		}
	};

	/// What each level leaves out (for the log and the notes): every level also leaves out the ones before it.
	inline const char* levelText(int level)
	{
		switch (level)
		{
		case 0: return "everything drawn";
		case 1: return "no heat haze / air ring, no new rotor-wash dust";
		case 2: return "+ ambient occlusion at Low, simple shadow edges";
		case 3: return "+ sun shadow map one size smaller";
		case 4: return "+ shadow map two sizes smaller (not below 2048 yet)";
		case 5: return "+ render scale 1.0";
		case 6: return "+ no ambient occlusion";
		case 7: return "+ classic water, no TAA";
		default: return "+ shadow map down to 1024";
		}
	}

	/// The shadow map's side at a level (never above the chosen size; not below 2048 before level 8, never below 1024)
	inline unsigned shadowMapSize(unsigned chosen, int level)
	{
		unsigned size = chosen ? chosen : 4096u;
		if (level >= 3 && size > 2048u)
			size /= 2u;
		if (level >= 4 && size > 2048u)
			size /= 2u;
		if (level >= 8 && size > 1024u)
			size = 1024u;
		return size;
	}

	// perffix: what each level takes out (the renderer set-up code reads these)
	inline bool simpleShadowEdges(int level) { return level >= 2; }
	inline bool aoLow(int level) { return level >= 2; }
	inline bool noRenderScale(int level) { return level >= 5; }
	inline bool noAo(int level) { return level >= 6; }
	inline bool noWater(int level) { return level >= 7; }
	inline bool noTaa(int level) { return level >= 7; }
}
