# SuperCollider tests

Headless sclang tests for the server-side behavior animism-cvgl's own messages rely on — buffer
semantics, `/b_setn` atomicity, group topology, `In.ar`, the `phrase`/`phraseDriver` chain — things
that are easier to measure than to reason about.

They run through the SuperCollider repo's harness, which needs that repo at
`~/Documents/SuperCollider` (or `$SC_ROOT`). The harness, the `PASS`/`FAIL`/`HAZARD` outcomes,
`~report`, the env vars and how to write a test are documented in that repo's `test/README.md`.

```bash
./tests/sc/run.sh                        # this folder's test_*.scd
./tests/sc/run.sh test_index_in_between  # one file (.scd optional)
./tests/sc/parse.sh path/to/file.scd ... # parse check only: no server, a few seconds
```

Call both bare, from the repo root (no `cd`, pipe or redirect): sclang cannot start inside
Claude Code's Bash sandbox, and the sandbox exclusions match only the bare call.

The tests that exercise the SC framework itself (panning, sends, receives, ambisonics, sample
watching) live in the SuperCollider repo's `test/`.

## What is currently measured

`test_buffer_semantics.scd` — `/b_setn` scopes the write, not the buffer: after
writing 2 values into a 128-frame buffer, `numFrames` is still 128 and the
untouched frames keep the previous occupant's data — and that leftover is still
ascending, so it reads as a perfectly plausible table rather than as garbage.

`test_index_in_between.scd` — `IndexInBetween.ar` sizes its scan from
`BufFrames`, so a partially-written pool slot is scanned across its leftover
tail. With an unterminated x table, a fresh slot collapses the parameter to 0 and
a recycled slot follows the *previous* occupant's breakpoints, giving a different
but entirely plausible envelope. Terminating the x table at 1.0 or 1.001 fixes
both, which is what `sc_lib.env` does on expansion — these assertions are why it
has to, not an outstanding bug. **Historical since 2026-09-19:** `~phraseLib.phrase` reads
through the `PhraseLookup` UGen now, which ends the table at the first decrease in x, and
`Phrase:expand` appends a `-1` end mark instead of a terminator; the equivalent measurement is
`PhraseLookup_verify.scd` case 9b in the SC repo.

`test_bsetn_atomicity.scd` — a `/b_setn` does not tear against a UGen reading the
same buffer, so a pooled slot can be rewritten in place instead of
double-buffered.

`test_xy_bundle_atomicity.scd` — two `/b_setn` in one bundle are read as a pair
(0 mismatched samples); the same writes as separate messages are not (8–120
mismatches, all new-x-against-old-y). Bundling is what makes an in-place envelope
swap safe.

The four above correspond to items 1 and 2 of `docs/sc-sequencing-plan.md`, which
is written against these numbers.

`test_group_topology.scd` — which groups a `clientID`-1 boot actually creates,
that both the boot script's persistent synths and every Lua voice land in
group 1, and that `/g_freeAll 1` therefore deletes the fx chain. Also the
properties the voice-group fix depends on: a duplicate `/g_new` is harmless, and
both `/g_freeAll` and `/s_new` on a missing group reply `/fail` naming the
command and the group (item 6). The app repairs the first and only reports the
second — a group that vanished mid-session wants attention, not self-healing.

Reproducing that one needs `maxLogins = 2` set **before** the server is created,
for the reason in `ARCHITECTURE.md` §9 dev notes.

`test_group_clear.scd` — `/g_freeAll` on a parent **deletes** its sub-groups; `/g_deepFree`
frees synths recursively and leaves every group standing. Both directions, each measured by
placing a synth in the sub-group *afterwards* and listening — the difference is invisible until
something tries to use it again. This is what `SuperColliderManager::reset()` rests on.

`test_in_bus.scd` — `In.ar`'s BUS may be a UGen and follows an `/n_set`; its numChannels may not.
That asymmetry is what the pull side is built on: the width bakes in, the bus stays a control.

`test_chain.scd` — runtime synth chains. `\link` is the fourth offer key and it is *plumbing*:
one direct write to a private bus, no gain slot, and a width the def has to
declare because there is no `~sends` entry behind a chain bus. `from:` accepting a NUMBER is the
mirror image on the read side. Both ends default to bus **−1**, which is not a bus: they clamp and
mute, because bus 0 is hardware output 0 and an unwired stage must be silent rather than arriving
at a speaker. Section 4 is the one that needed a server: freeing a group reports `/n_end` for every
child **and for the group node itself**, both when freed explicitly and when a stage's
`doneAction: 14` frees it — the client side owns a chain's buses against the group, so a quiet
cascade would leak a slot per chain with nothing to say why.

``probe_audio_chain.scd` — also `probe_`, and the only file here that boots the **real**
project (`start_sc_server.scd`, port 9999) and plays every SynthDef through the whole
chain, printing L/R RMS off the actual output buses. It prints numbers rather than
asserting, because the right balance for a def is a musical judgement. Needs port 9999
free. Its header carries the three things that silently produce zeros: the meter must be
at the tail of **group 1** (this server is `clientID` 1, so its default group precedes
group 1 and `Synth.tail(nil, …)` runs *before* the voices), the meter must be validated
against a known signal in the same run, and a chain's `out` must be wired, because a framework-built def's `\out` is -1 (silent)
until something fills it.
