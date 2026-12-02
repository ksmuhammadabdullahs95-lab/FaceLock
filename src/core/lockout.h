// Failed-scan back-off. Pure functions so the policy can be unit tested.
#pragma once
#include <cstdio>
#include <string>

namespace fl {

struct LockoutState { int fails = 0; long long last = 0; };

inline LockoutState ParseLockout(const std::string& s) {
    LockoutState st; int f = 0; long long t = 0;
    if (sscanf(s.c_str(), "%d %lld", &f, &t) == 2 && f >= 0 && f < 1000) { st.fails = f; st.last = t; }
    return st;
}
inline std::string SerializeLockout(const LockoutState& s) {
    char b[64]; snprintf(b, sizeof b, "%d %lld", s.fails, s.last); return b;
}
// Pause doubles with every failure beyond the limit (capped at 1 hour).
inline long long PauseSeconds(const LockoutState& s, int maxFails, int baseSec) {
    if (s.fails < maxFails) return 0;
    long long p = baseSec; int extra = s.fails - maxFails;
    for (int i = 0; i < extra && p < 3600; i++) p *= 2;
    return p > 3600 ? 3600 : p;
}
inline long long PauseRemaining(const LockoutState& s, long long now, int maxFails, int baseSec) {
    long long p = PauseSeconds(s, maxFails, baseSec);
    if (!p) return 0;
    long long left = s.last + p - now;
    if (now < s.last) left = p;     // clock moved backwards: be conservative
    return left > 0 ? left : 0;
}
// Failures older than the pause window are forgiven.
inline LockoutState OnFailure(LockoutState s, long long now, int maxFails, int baseSec) {
    if (s.fails >= maxFails && PauseRemaining(s, now, maxFails, baseSec) == 0 && now - s.last > 2 * PauseSeconds(s, maxFails, baseSec))
        s.fails = 0;
    s.fails++; s.last = now; return s;
}
inline LockoutState OnSuccess() { return LockoutState{}; }

}  // namespace fl
