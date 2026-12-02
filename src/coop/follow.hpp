#pragma once
// How the partner's copy follows the partner: walk/run/sprint with npc-move-to, a gentle pull on
// flat ground, a precise settle when the partner stands, and a snap (instant move) when it is far
// behind or stuck. Pure decisions (unit tested); partner.cpp carries them out. Numbers from
// tlou-together 0.43 play tests.
#include <cmath>
#include <cstdint>
#include <cstring>

#include "coop/trail.hpp"

namespace coop {

struct FollowInput {
	uint64_t now = 0;
	Loc cur;            // the copy now
	Loc target;         // the partner (delayed)
	Loc before;         // the partner 250 ms earlier than target
	bool onScreen = true;     // the copy or the target is in view
	bool canPull = true;      // set-object-locator exists
	uint64_t spawnedAt = 0;
};

struct FollowCmd {
	enum Kind { None, Snap, Settle, Move, Abandon } kind = None;
	int mode = 0;          // Move: 0 walk, 1 run, 2 sprint
	float goal[3]{};       // Move: where to
	bool pull = false;     // put the copy at pullPos (any kind, also None)
	float pullPos[3]{};
	float err = 0;         // distance copy -> partner
};

class Follow {
public:
	void Reset() { *this = Follow(); }

	// Call about 10 times a second.
	FollowCmd Step(const FollowInput& in) {
		FollowCmd cmd;
		const float err = Dist(in.cur.pos, in.target.pos);
		cmd.err = err;
		const float rawSpeed = Dist(in.before.pos, in.target.pos) / 0.25f;
		const float speed = rawSpeed > 8.0f ? 0.0f : rawSpeed;  // a jump/teleport of the partner is not running

		// Stuck: hardly moved for 2.5 s while more than 4 m behind (ladders, drops: move-to won't go there).
		if (Dist(in.cur.pos, movedFrom_) > 0.5f || err < 4.0f || !movedAt_) {
			memcpy(movedFrom_, in.cur.pos, sizeof(movedFrom_));
			movedAt_ = in.now;
		}
		const bool stuck = err > 4.0f && in.now - movedAt_ > 2500;

		// Judge each snap once: did it bring the copy closer?
		if (!judged_ && in.now - lastSnap_ > 500) {
			judged_ = true;
			useless_ = err > errAtSnap_ - 1.0f ? useless_ + 1 : 0;
			// A fresh copy the game keeps pulling back to its spawner (Boston: 50 m, Jackson: 12-16 m): try another spawner.
			// Pulled back far (75 m in the Boston QZ): after the first useless snap, so it doesn't fly to and fro.
			if (((useless_ >= 3 && err > 8.0f) || (useless_ >= 1 && err > 30.0f)) && in.now - in.spawnedAt < 30000) {
				cmd.kind = FollowCmd::Abandon;
				return cmd;
			}
		}

		// Snap: far, stuck, or 4.5 m behind while nobody looks. Right after spawning every second
		// (the game moves a new copy back to its spawner once); after two useless snaps every 10 s.
		if (err > 8.0f || stuck || (err > 4.5f && !in.onScreen)) {
			const bool fresh = in.now - in.spawnedAt < 15000;
			if (in.now - lastSnap_ < (useless_ >= 2 && !fresh ? 10000u : 1000u)) return cmd;
			lastSnap_ = lastCmd_ = in.now;
			errAtSnap_ = err;
			judged_ = false;
			movedAt_ = 0;
			lastMode_ = -1;
			cmd.kind = FollowCmd::Snap;
			return cmd;
		}

		// The partner stands: after 0.7 s put the copy exactly on their spot and facing (once per stop
		// for the turn, again only when off by more than 0.8 m: every placement restarts its animation).
		if (speed < 0.3f) {
			if (!standingSince_) standingSince_ = in.now;
		} else {
			standingSince_ = 0;
		}
		if (standingSince_ && in.now - standingSince_ >= 700 && err < 3.0f) {
			const float yawOff = std::fabs(YawDiff(in.cur.rot, in.target.rot));
			if ((err > 0.8f || (yawOff > 0.45f && settledFor_ != standingSince_)) && in.now - lastSettle_ >= 2000) {
				settledFor_ = standingSince_;
				lastSettle_ = lastCmd_ = in.now;
				lastMode_ = -1;
				cmd.kind = FollowCmd::Settle;
			}
			return cmd;
		}
		if (speed < 0.5f && err < 0.8f) return cmd;

		// Gentle pull on flat ground when 3..8 m behind: half of the extra distance.
		if (in.canPull && speed > 0.5f && err > 3.0f && std::fabs(in.target.pos[1] - in.cur.pos[1]) < 0.8f) {
			const float k = 0.5f * (err - 3.0f) / err;
			cmd.pull = true;
			for (int i = 0; i < 3; ++i) cmd.pullPos[i] = in.cur.pos[i] + (in.target.pos[i] - in.cur.pos[i]) * k;
		}

		// Walk/run/sprint by the partner's speed plus catching up, with hysteresis.
		const float want = speed + (err > 1.0f ? (err - 1.0f) * 1.2f : 0.0f);
		int mode = lastMode_;
		if (mode < 0) mode = want < 1.5f ? 0 : want < 3.5f ? 1 : 2;
		else if (mode == 0 && want > 1.7f) mode = want > 3.7f ? 2 : 1;
		else if (mode == 1) mode = want < 1.3f ? 0 : want > 3.7f ? 2 : 1;
		else if (mode == 2 && want < 3.2f) mode = want < 1.3f ? 0 : 1;

		// Aim a little ahead (max 1 m, so a speed spike does not send it into a wall).
		float goal[3] = { in.target.pos[0], in.target.pos[1], in.target.pos[2] };
		const bool moving = speed > 0.5f;
		if (moving) {
			const float dx = (in.target.pos[0] - in.before.pos[0]) * 4.0f * 0.35f, dz = (in.target.pos[2] - in.before.pos[2]) * 4.0f * 0.35f;
			const float d = std::sqrt(dx * dx + dz * dz), s = d > 1.0f ? 1.0f / d : 1.0f;
			goal[0] += dx * s;
			goal[2] += dz * s;
		}
		// Same mode and goal close to the last one: no new command (each one restarts the path).
		// The pull (if any) is still carried out: kind None with pull = true.
		if (mode == lastMode_ && Dist(goal, lastGoal_) < (moving ? 1.2f : 0.75f) && in.now - lastCmd_ < 1500) return cmd;
		memcpy(lastGoal_, goal, sizeof(goal));
		memcpy(cmd.goal, goal, sizeof(goal));
		cmd.mode = mode;
		cmd.kind = FollowCmd::Move;
		lastMode_ = mode;
		lastCmd_ = in.now;
		return cmd;
	}

private:
	float movedFrom_[3]{};
	uint64_t movedAt_ = 0, lastSnap_ = 0, lastCmd_ = 0, standingSince_ = 0, settledFor_ = 0, lastSettle_ = 0;
	float errAtSnap_ = 0, lastGoal_[3]{};
	int useless_ = 0, lastMode_ = -1;
	bool judged_ = true;
};

}  // namespace coop
