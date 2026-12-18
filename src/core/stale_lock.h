#pragma once
#include <QtGlobal>

// Whether a lock file whose tryLock() just failed may be removed
// as stale. A known-dead owner process (Linux /proc check) is
// stale immediately. With lock info but no liveness knowledge
// the owner is presumed alive. With no lock info at all (the
// file was created before its owner wrote pid/hostname, or is
// unreadable) the file must be older than the stale-lock time
// first: removing a just-created lock would steal it from the
// process that is starting up right now. A negative age is the
// caller's "file vanished / no usable timestamp" sentinel, so
// there is nothing left to protect and the retry after removal
// decides; a future timestamp (clock skew) must be clamped to
// 0 by the caller, never passed through as a negative age.
inline bool lockFileIsStale(bool hasLockInfo, bool ownerProcessAliveKnown,
                            bool ownerProcessAlive, qint64 lockAgeMs,
                            qint64 staleLockTimeMs) {
  if (ownerProcessAliveKnown)
    return !ownerProcessAlive;
  if (hasLockInfo)
    return false;
  if (lockAgeMs < 0)
    return true;
  return lockAgeMs > staleLockTimeMs;
}
