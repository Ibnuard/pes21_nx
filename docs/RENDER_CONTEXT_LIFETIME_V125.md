# Render context lifetime review v125

The user again reports transparent players, missing heads and stretched face
geometry on the first launch after an update, followed by normal rendering on
a second launch. No new matched first/second-launch device journals were
available during this review. The older v43/v48/v56 findings do not establish
the cause of this newer report.

## Reproduced wrapper boundaries

Executable host replays of the actual source reproduced four defects before
the change:

- Two threads making their first contexts current concurrently could both
  choose the same previously empty registry slot, then overwrite its owner.
  A barrier inside the modeled driver call makes this ordering deterministic.
- A thread switching contexts retained tracked programs, framebuffer names,
  textures and pending scene-composition records from its previous context.
- A failed context-destruction call still erased the existing registry entry.
- Exhausting the bounded thread registry overwrote active slot zero.

The private fallback-program cache also retained its old EGL handle and its
one-time compilation flag after destruction. A recycled handle could therefore
reuse a previous object's program or permanently failed compilation attempt.
The tests cover this separately for successful and failed compilation.

## Changes and EGL preservation

Real make-current calls remain outside the registry lock. Successful calls
claim/revalidate a slot under a narrow publication lock; already-current
deduplication and ordinary GL tracking do not acquire that lock. A full table
forwards the native operation with tracking unavailable instead of evicting
another thread. Switching contexts clears the previous tracking values.
When the fallback compositor has no known native program value, it queries
the actual current program before restoring it.

Failed make-current and destroy calls preserve the prior tracking. Successful
EGL destruction may be deferred while a context or surface is still current.
Those entries are marked retired and remain usable for current draws; retired
handles no longer bypass real make-current calls. Releasing a retired context
clears its private fallback, upload-budget and overlay-VAO keys after its last
registered owner is gone. Successful context creation also invalidates a
recycled handle, including handles outside the bounded thread registry.
Surface retirement preserves current compositor tracking until release.

The cache miss/compilation path is serialized, while successful fallback-cache
lookups remain lock-free. There are no new GL deletion calls, GPU waits,
readbacks, cache purges, loading delays, native texture/mesh changes or quality
reductions. Native EGL calls retain their arguments and return values.

## Evidence and limits

`tests/test_gl_context_lifecycle_v125.py` exercises first-bind concurrency,
context migration, failed calls, registry exhaustion, deferred destruction,
release/transfer, recycled handles, compilation failure and surface retirement.
Adjacent compositor, private-VAO, uniform/binary invalidation and startup-audit
tests preserve their existing behavior.

These are wrapper lifecycle defects and host reproductions. They do not show
that the reported Switch session took these paths or that this candidate fixes
the first-launch player corruption. Native dynamic upload lookups can bypass
some static upload-budget wrappers; their use in the reported session remains
unknown and this review does not change those routes. Hardware acceptance still
requires the same updated NRO, assets and match setup on consecutive application
launches, preserving both startup-audit journals before another restart.
