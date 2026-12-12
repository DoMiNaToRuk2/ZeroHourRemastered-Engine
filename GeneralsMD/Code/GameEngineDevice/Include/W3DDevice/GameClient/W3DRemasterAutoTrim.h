// 0 Hour Remastered (smooth track): RemasterAutoTrim - "keep the frame rate smooth (trim effects when busy)".
// The pure decision part: given each drawn frame's length it says when to drop one more step of the client's visual extras
// and when to bring one back. No engine types, so the offline self-test compiles it alone. Drawing only: the level is read by
// renderer set-up code and client effects, never by game logic, never saved, never sent.
#pragma once

namespace RemasterAutoTrim
{
	enum { MAX_LEVEL = 4 };
	const float DEFAULT_TARGET_FPS = 55.0f;	///< slower than this for TRIM_SECONDS = one step down
	const float TRIM_SECONDS = 1.0f;
	const float SETTLE_SECONDS = 0.5f;	///< after a change the next second starts counting only after this
	const float RESTORE_SECONDS = 3.0f;	///< comfortably fast for this long = one step back (doubles when a restore did not hold)
	const float RESTORE_SECONDS_MAX = 60.0f;
	const float HITCH_SECONDS = 0.25f;	///< a frame longer than this is a load or a one-off stall: trimming cannot help it, not counted

	struct Controller
	{
		float targetFps, restoreFps;
		float ema;	///< the smoothed frame length in seconds (0 = no frame yet)
		float slow, fast;	///< seconds spent below the target / above the restore rate in a row
		float restoreWait;	///< how long it must stay fast before one step comes back
		float sinceRestore;	///< seconds since the last step came back
		float calm;	///< seconds at level 0 without a trim
		int level, trims, restores;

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
		}

		float fps() const { return ema > 0.0f ? 1.0f / ema : 0.0f; }

		/// One drawn frame of dt seconds. Returns +1 when one more step was trimmed, -1 when one came back, else 0.
		int step(float dt)
		{
			if (!(dt > 0.0f) || dt > HITCH_SECONDS)
				return 0;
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
			if (slow >= TRIM_SECONDS)
			{
				if (level >= MAX_LEVEL)
				{
					slow = TRIM_SECONDS;	// nothing left to drop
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
		case 2: return "+ ambient occlusion at Low";
		case 3: return "+ sun shadow map one size smaller";
		default: return "+ shadow map two sizes smaller (never below 2048), classic particle edges";
		}
	}

	/// The shadow map's side at a level (never below 2048, never above the chosen size)
	inline unsigned shadowMapSize(unsigned chosen, int level)
	{
		unsigned size = chosen ? chosen : 4096u;
		if (level >= 3 && size > 2048u)
			size /= 2u;
		if (level >= 4 && size > 2048u)
			size /= 2u;
		return size;
	}
}
