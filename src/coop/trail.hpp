#pragma once
// The partner's recent positions and the position to show "delay" ms ago, interpolated.
// The sender's clock smooths network jitter. Pure (unit tested); the caller locks.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace coop {

struct Loc {
	float pos[3]{};
	float rot[4]{ 0, 0, 0, 1 };
};

inline float Dist(const float a[3], const float b[3]) {
	const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
	return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// Yaw difference of two quaternions around the vertical (-pi..pi).
inline float YawDiff(const float a[4], const float b[4]) {
	auto yaw = [](const float q[4]) { return std::atan2(2.0f * (q[3] * q[1] + q[0] * q[2]), 1.0f - 2.0f * (q[1] * q[1] + q[0] * q[0])); };
	float d = yaw(a) - yaw(b);
	while (d > 3.14159265f) d -= 6.28318531f;
	while (d < -3.14159265f) d += 6.28318531f;
	return d;
}

inline void Lerp(const Loc& a, const Loc& b, float t, Loc& out) {
	for (int i = 0; i < 3; ++i) out.pos[i] = a.pos[i] + (b.pos[i] - a.pos[i]) * t;
	const float dot = a.rot[0] * b.rot[0] + a.rot[1] * b.rot[1] + a.rot[2] * b.rot[2] + a.rot[3] * b.rot[3];
	const float sign = dot < 0 ? -1.0f : 1.0f;
	float len = 0;
	for (int i = 0; i < 4; ++i) {
		out.rot[i] = a.rot[i] + (b.rot[i] * sign - a.rot[i]) * t;
		len += out.rot[i] * out.rot[i];
	}
	if (len > 1e-8f)
		for (float& r : out.rot) r /= std::sqrt(len);
}

class Trail {
public:
	void Clear() { *this = Trail(); }

	// senderMs: the sender's clock (0: none, local test).
	void Record(uint64_t nowMs, const Loc& l, uint32_t senderMs = 0) {
		uint64_t t = nowMs;
		if (senderMs) {
			// Re-anchor when packets stall or the sender's clock jumps; then time = local base + sender delta.
			if (!lastArrival_ || nowMs - lastArrival_ > 500 || senderMs < lastSender_ || senderMs - lastSender_ > 500) {
				senderBase_ = senderMs;
				localBase_ = nowMs;
			}
			lastSender_ = senderMs;
			lastArrival_ = nowMs;
			t = localBase_ + (senderMs - senderBase_);
			if (t > nowMs || t + 180 < nowMs) {  // drifted: anchor again
				senderBase_ = senderMs;
				localBase_ = nowMs;
				t = nowMs;
			}
		}
		const Sample& last = s_[(head_ + kN - 1) % kN];
		if (last.t && (t < last.t || t - last.t < 12)) return;  // max ~80 samples/s
		s_[head_++ % kN] = { t, l };
	}

	bool Empty() const { return !s_[(head_ + kN - 1) % kN].t; }
	uint64_t LastTime() const { return s_[(head_ + kN - 1) % kN].t; }

	// Position `delay` ms before now; false if nothing recorded.
	bool At(uint64_t nowMs, uint64_t delay, Loc& out) const {
		const uint64_t want = nowMs > delay ? nowMs - delay : 0;
		const Sample *older = nullptr, *newer = nullptr;
		for (int i = 1; i <= kN; ++i) {
			const Sample& s = s_[(head_ - i + kN * 2) % kN];
			if (!s.t) break;
			if (s.t <= want) {
				older = &s;
				break;
			}
			newer = &s;
		}
		if (older && newer && newer->t > older->t) {
			Lerp(older->l, newer->l, std::clamp(static_cast<float>(want - older->t) / static_cast<float>(newer->t - older->t), 0.0f, 1.0f), out);
			return true;
		}
		if (older || newer) {
			out = (older ? older : newer)->l;
			return true;
		}
		return false;
	}

private:
	static constexpr int kN = 256;
	struct Sample {
		uint64_t t = 0;
		Loc l;
	};
	Sample s_[kN];
	int head_ = 0;
	uint32_t senderBase_ = 0, lastSender_ = 0;
	uint64_t localBase_ = 0, lastArrival_ = 0;
};

}  // namespace coop
