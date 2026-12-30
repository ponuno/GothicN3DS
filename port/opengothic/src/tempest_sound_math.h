// Pure stereo panning / distance attenuation math for the port's Tempest
// SoundEffect adapter. Kept in a header so the host tests can check the
// formulas without touching an audio device or the OpenGothic sources.
#pragma once

#include <algorithm>
#include <cmath>

namespace TempestPortSound {

struct Gain {
	float left = 1.0f;
	float right = 1.0f;
};

struct Listener {
	float x = 0.0f, y = 0.0f, z = 0.0f;
	float frontX = 0.0f, frontY = 0.0f, frontZ = -1.0f;
	float upX = 0.0f, upY = 1.0f, upZ = 0.0f;
};

inline float clampVolume(float v) {
	if (!std::isfinite(v) || v <= 0.0f) return 0.0f;
	return std::min(v, 1.0f);
}

// Matches the OpenAL linear distance model used by the upstream Tempest
// backend (AL_LINEAR_DISTANCE, reference distance 0): gain = 1 - dist/maxDist.
// A non-positive (or non-finite) maxDistance means "no attenuation".
inline float distanceAttenuation(float dist, float maxDistance) {
	if (!(maxDistance > 0.0f) || !std::isfinite(maxDistance)) return 1.0f;
	if (!(dist > 0.0f) || !std::isfinite(dist)) return 1.0f;
	return std::clamp(1.0f - dist / maxDistance, 0.0f, 1.0f);
}

inline bool normalize3(float& x, float& y, float& z) {
	const float len2 = x * x + y * y + z * z;
	if (!(len2 > 1e-12f) || !std::isfinite(len2)) return false;
	const float inv = 1.0f / std::sqrt(len2);
	x *= inv;
	y *= inv;
	z *= inv;
	return true;
}

// Right = cross(front, up), the same listener basis OpenAL derives from
// AL_ORIENTATION. OpenGothic's Camera::listenerPosition() projects the camera
// axes through the inverse view-projection, so this cross product yields the
// actual screen-right world direction for that camera as well.
inline void listenerRight(const Listener& l, float& rx, float& ry, float& rz) {
	float fx = l.frontX, fy = l.frontY, fz = l.frontZ;
	if (!normalize3(fx, fy, fz)) {
		fx = 0.0f; fy = 0.0f; fz = -1.0f;
	}
	float ux = l.upX, uy = l.upY, uz = l.upZ;
	if (!normalize3(ux, uy, uz)) {
		ux = 0.0f; uy = 1.0f; uz = 0.0f;
	}
	rx = fy * uz - fz * uy;
	ry = fz * ux - fx * uz;
	rz = fx * uy - fy * ux;
	if (normalize3(rx, ry, rz)) return;

	// Degenerate front/up (parallel): pick any up axis not parallel to front.
	float ax = 0.0f, ay = 1.0f, az = 0.0f;
	if (std::fabs(fy) >= 0.9f) {
		ax = 1.0f; ay = 0.0f; az = 0.0f;
	}
	rx = fy * az - fz * ay;
	ry = fz * ax - fx * az;
	rz = fx * ay - fy * ax;
	if (!normalize3(rx, ry, rz)) {
		rx = 1.0f; ry = 0.0f; rz = 0.0f;
	}
}

// Non-positional sounds (UI, music, dialogue wavs without a position) stay
// centered and are only scaled by the device global volume.
inline Gain centerGain(float volume, float globalVolume) {
	const float g = clampVolume(volume) * clampVolume(globalVolume);
	return {g, g};
}

// Positional gain: linear distance fade * constant-center stereo balance.
// pan = dot(normalize(source - listener), right) in [-1, 1];
// left = gain * (1 - pan), right = gain * (1 + pan), clamped to [0, 1].
// At the center (pan == 0) both ears receive the full gain, so a sound at the
// listener or directly ahead/behind is as loud as the old unpanned backend.
inline Gain positionalGain(float sx, float sy, float sz, const Listener& listener,
                           float volume, float maxDistance, float globalVolume) {
	const float dx = sx - listener.x;
	const float dy = sy - listener.y;
	const float dz = sz - listener.z;
	const float dist2 = dx * dx + dy * dy + dz * dz;
	const float dist = std::sqrt(dist2);
	const float atten = distanceAttenuation(dist, maxDistance);

	float rx = 1.0f, ry = 0.0f, rz = 0.0f;
	listenerRight(listener, rx, ry, rz);

	float pan = 0.0f;
	if (dist > 1e-6f && std::isfinite(dist)) {
		pan = (dx * rx + dy * ry + dz * rz) / dist;
		pan = std::clamp(pan, -1.0f, 1.0f);
	}

	const float gain = clampVolume(volume) * clampVolume(globalVolume) * atten;
	const float leftPan = std::clamp(1.0f - pan, 0.0f, 1.0f);
	const float rightPan = std::clamp(1.0f + pan, 0.0f, 1.0f);
	return {std::clamp(gain * leftPan, 0.0f, 1.0f),
	        std::clamp(gain * rightPan, 0.0f, 1.0f)};
}

} // namespace TempestPortSound
