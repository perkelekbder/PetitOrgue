# Petit Orgue development strategy

**Baseline:** [v0.1.1 public preview](https://github.com/perkelekbder/PetitOrgue/releases/tag/v0.1.1). **Status:** proposed direction; the milestones below are planned work, not released features or delivery dates.

## Direction

Make Petit Orgue a dependable instrument for playing and recording GrandOrgue organs in Logic Pro. Prioritize reliable playback, installation and project recall before expanding the feature set. Keep development incremental: each task should deliver one observable improvement with a clear way to check it.

The recommended next task is **a small playback diagnostics report in Settings**, followed by a controlled Friesach playback check in Logic. This will establish whether the recent sample-memory changes have resolved the reported problem in normal use and identify any remaining bottleneck.

## What already exists

The preview includes a C++ GrandOrgue-based engine, an AUv2 stereo instrument, native AppKit controls, an interactive Console, background organ replacement, MIDI channel and CC11 expression routing, project state recall and host save-change notifications. Console artwork fits fully above a thin footer; Settings contains routing and fallback controls.

Playback uses a 4,096-voice pool and 64-sample processing. The host is told about the 64-sample latency; MIDI and control changes are also rounded to that grid. The engine master gain is fixed at unity. Floating-point output can exceed 0 dBFS. Lossless sample compression and bounded sample-RAM reservation reduce paging pressure.

The public release provides a ZIP, installer, corresponding sources and checksums. Its current binary requires Apple Silicon and macOS 27.3 or later. The component is ad-hoc signed, the installer is unsigned, and neither is notarized.

Important gaps remain: broader macOS support, confirmed performance across more real projects, portable organ references, more complete Console rendering, configurable MIDI CC assignments and standard AU parameter automation. **Save-change notifications already work; they do not make controls recordable as host automation.**

The [README](README.md) describes current behavior. This document describes what to develop next.

## Decisions to preserve

- **Keep the C++ audio engine.** A language rewrite is not a performance strategy. Use profiling to justify changes. Swift can be considered for a specific interface feature if it offers a clear benefit, without moving DSP into the UI layer.
- **Protect the audio callback.** File access, allocation, locks, sample-RAM reservation, organ construction and destruction belong outside rendering. UI and diagnostics must not introduce callback stalls.
- **Keep the Console-first interface.** No plug-in header, Console bezels or Console scroll bars. Preserve proportional full-panel fitting and the small Select / Load / Unload footer, with Settings on the right.
- **Keep 64-sample processing as the default.** Sample-exact timing is a later renderer project, with its own performance and sound checks.
- **Keep the engine master at 0 dB.** Do not silently attenuate or clip the mix. Use host gain for output management; expression controls retain their organ-specific function.
- **Protect saved projects.** Preserve the AU type, subtype, manufacturer and existing bundle identity. Maintain migration from supported state formats. Changing the visible product name must not create a different instrument identity.
- **Keep sample sets separate.** Do not bundle third-party organs or artwork without permission. Keep required source, attribution and license material with binary releases.

## Priority and milestone map

| ID | Priority | Milestone | Completion means |
| --- | --- | --- | --- |
| M1 | First | Playback evidence and reliability | Remaining Friesach issues are reproduced or ruled out in Logic under recorded conditions; failures have actionable diagnostics. |
| M2 | First | Accessible public releases | An explicitly supported older macOS baseline is tested; downloads have a repeatable build/package process and a signing path. |
| M3 | Next | Reliable organ access and relocation | A moved or temporarily unavailable organ can be relinked without losing its saved registration. |
| M4 | Next | Broader Console compatibility | More organ-supplied panels render and operate correctly while remaining fully visible. |
| M5 | Next | Flexible MIDI control | Users can assign supported CC messages and switches deliberately, save them and recover from stuck notes. |
| M6 | After the state/control contract is ready | Host automation | Logic can record and replay a first expression parameter with stable identity and correct gestures. |
| M7 | Evidence-driven | Further performance improvements | Measured bottlenecks improve without changing sound, exhausting RAM or harming other instances. |
| M8 | Later | Stable-release qualification | Installation, playback, recall and support boundaries are repeatable on the declared platform matrix. |

M1 and M2 can advance independently. Signing credentials should not block playback fixes. M3 should inform persistence design before M5 and M6 add more saved mappings. M4 can proceed after the initial reliability check. Avoid starting every milestone at once.

## M1 — Establish and improve playback reliability

### Small tasks

1. Add a **Copy diagnostics** action in Settings. Include plug-in version, host-reported sample rate and buffer information, organ identity, processing mode, sample-pool size and residency result. Do not copy full personal file paths by default.
2. Add inexpensive counters for useful failures: event-queue overflow, voice-allocation rejection and render errors. If callback timing measurement is added, make its overhead measurable and keep formatting and reporting outside rendering.
3. Repeat the Friesach and Kassel comparison in Logic, switching within one instance as reported by the user. Check single-stop playing, Schwellerwerk tutti, coupled chords, note releases and long holds, with the editor both open and closed.
4. Fix the largest demonstrated problem, then repeat the same workload. Treat sample paging, voice exhaustion, signal clipping and excessive DSP time as separate causes.

### Acceptance

Record the Mac, available RAM, organ definition, enabled registration, sample rate, host buffer and RAM-residency state. Establish a two-minute heavy-registration reference run at 44.1 kHz / 512 frames with no missed callback deadlines or unexplained missing notes on the reference machine. This is an initial workload target, not a promise for every organ and Mac. Check lower buffers separately and document their practical limits.

Exercise repeated load / cancel / replace / unload cycles and two instances within the supported RAM budget. Larger combinations that exceed the budget must remain understandable and recoverable. Resident memory must be released after retirement or teardown. A RAM reservation failure must not become an audio-thread operation or a UI hang.

Do not mark the original Logic performance issue closed solely because a standalone AU test passes. Obtain a repeatable Logic check after the memory changes.

## M2 — Make releases practical to install

### Small tasks

1. Choose an older macOS deployment target and test its feasibility. **Investigate macOS 14 as a candidate**, subject to dependency and API availability; this is not a support commitment.
2. Build every bundled dependency for the chosen target. Setting only the plug-in's deployment flag cannot lower the requirements of its libraries. Do not rewrite binary version metadata to claim compatibility.
3. Move dependency versions, source hashes, patches and build options into a maintained release manifest. Make builds independent of whatever Homebrew happens to have installed on the developer's Mac.
4. Automate build, library relocation, package creation, source assembly, checksums and release checks. The source archive must continue to include corresponding dependency sources and recipes.
5. When credentials are available, add Developer ID application signing, installer signing, notarization and stapling. Keep credentials outside source control and logs.

### Acceptance

Install and load the downloaded artifacts on both the declared oldest macOS version and a current test system. Verify discovery, MIDI playback, Console interaction, state recall and removal. Test both ZIP and installer paths, including an existing installation. Users must not need Homebrew to run the plug-in.

Derive the advertised minimum OS from the actual component and all bundled libraries, then confirm it by running the product. Inspect package contents and verify uploaded asset hashes. Never replace assets or move a tag for an already published release; issue a new version.

**External dependency:** signing and notarization require suitable user-controlled Apple identities and credentials. Until available, keep previews clearly labeled with their actual signing status.

## M3 — Preserve projects when organs move

### Small tasks

1. Introduce a durable organ reference: retain the existing path for migration, add a validated organ identity, and investigate bookmarks and folder access in the actual AU host environment.
2. Add **Locate organ…** when an organ is missing or inaccessible. Keep its saved registration and routing pending while the user resolves the location.
3. Validate the replacement definition before applying controls. Matching by array position alone must not apply a registration to a different organ accidentally.
4. Check Documents, Downloads, external drives, disconnected volumes and renamed folders. Handle denied access and invalid bookmarks explicitly.

### Acceptance

A project can be saved, closed, moved with its sample set, reopened and relinked without losing its intended stops, couplers, expression or routing. Cancelling relinking leaves that saved intent intact. Reading a project must not spuriously mark it dirty; a user-confirmed location change should save normally.

Continue to read state versions 1–4. Introduce another schema version only when needed, with migration checks and a defined policy for unsupported future states. Do not assume that selecting one file grants access to all of its samples.

## M4 — Improve Console fidelity without growing the main UI

Develop one feature at a time, starting with features that block actual user organs:

1. Separate image masks and their transparency semantics.
2. Tiled and cropped images, with correct dimensions and layering.
3. Text labels and overlays, including font placement and scaling.
4. Graphical expression controls, synchronized with Settings and MIDI.
5. Generated layouts and animated keyboards, after their scope is understood.

Maintain a small compatibility list by organ and panel format. Use artwork supplied locally by users or material licensed for testing. Unsupported content should produce an actionable notice and leave Settings usable.

**Acceptance:** correct images, hit regions, state changes and read-only behavior at small, large, wide and tall window sizes; no cropping or Console scroll bars. Opening or animating the Console must not degrade playback. Include keyboard access and meaningful accessibility labels as controls are added.

Panel choice and window preferences should normally remain local UI preferences. Decide separately whether they belong in project state; avoid making a project dirty merely because someone changes the view.

## M5 — Extend MIDI routing deliberately

Start by making the existing CC11 expression mapping configurable for a single destination. Then add additional CC mappings, MIDI learn and switch control in separate increments.

Specify channel filtering, controller number, destination, value range and toggle versus momentary behavior. Handle conflicting assignments visibly. Persist mappings and validate them when an organ changes. A learn operation must listen to the intended instance's input and transfer results to the UI without blocking audio.

Add a clearly defined **Panic / All notes off** action in Settings and check recovery after routing changes, host transport changes and lost note-offs. Decide explicitly how CC120, CC123, sustain and unsupported messages should behave; the current renderer handles note messages, CC11 and CC123, rather than a complete MIDI implementation.

**Acceptance:** mapped hardware controls work through repeated project recall and organ replacement, stale controls cannot edit a replacement organ, and the existing channel-1 default remains predictable. Verify that each accepted mapping change is reflected in saved state and host change detection.

## M6 — Add real host automation

Treat this as a parameter and persistence design task, not another save-notification task.

1. Design stable parameter IDs and saved destinations before exposing parameters. Organ-dependent array indices must not silently change the meaning of existing automation.
2. Implement one fixed-ID expression parameter with an explicit, saved destination. Keep it separate from the fixed engine master gain.
3. Add host read/write and scheduled parameter handling, UI gesture notifications, and synchronization among host automation, MIDI and the editor. Define which source wins when changes coincide.
4. Verify Logic's Read, Touch and Latch behavior, offline bounce and project recall. Expand to additional expression slots or registration macros only after this first parameter is dependable.

**Acceptance:** Logic records a user gesture and replays it correctly after reopening the project. UI, MIDI and host updates do not create notification loops. Automation obeys the documented 64-sample timing model. Changing or relinking an organ cannot silently redirect old automation to an unrelated control.

## M7 — Optimize where measurements justify it

After M1 establishes a baseline, profile sample decoding, mixing, release tails, modulation and memory behavior independently. Prefer a small measured change to a broad renderer rewrite.

Possible investigations include hot-loop vectorization, faster loading, avoiding duplicate immutable sample data across compatible instances, and clearer handling of voice or RAM limits. Shared sample data requires explicit cache keys, ownership, eviction and residency accounting; it is a separate design, not a quick pointer-sharing change.

Preserve loaded sample precision and release variants by default. Do not hide memory problems by silently reducing sample quality. Keep RAM budgets bounded and report reservation failures. Any optional quality or memory mode must explain its effect and remain reproducible on recall.

Sample-exact event processing is deferred until the renderer can support it without returning to expensive one-sample rendering. It needs separate checks for fades, modulation, latency, CPU cost and audio continuity. Worker-thread rendering is also deferred until measurements justify its scheduling and multi-instance complexity.

## M8 — Qualify a stable release

Use milestone completion rather than a fixed date to decide when to call a release stable. Patch previews can address individual defects; broader feature previews should have an explicit scope. Do not reserve a version number until its contents are agreed.

A stable release should have:

- A declared and tested OS / architecture / host matrix and a dependable installation path.
- Documented performance limits with at least a small organ and a demanding organ, plus tests covering different supported Console formats.
- Predictable handling of inaccessible samples, low memory, interrupted loading and missing organs on recall.
- Stable project state and control identities, with migration checks.
- Repeatable build, signing, package and corresponding-source procedures.
- Clear user documentation, known limitations and a useful bug-report template.

Host automation is valuable but need not block a stable playing instrument if its absence is an explicit product decision. Unresolved playback, recall or installation failures should block it.

## Verification and release discipline

For each incremental task, state the user-visible result, the affected thread or state boundary, and the acceptance check before implementation. Run checks proportionate to the change.

| Change | Essential checks |
| --- | --- |
| Renderer, scheduling or sample memory | Repeatable audio comparison, realtime audit, heavy registration, note releases, deadline and teardown checks. |
| State, routing or automation | Old-state recall, live edits, stale-generation rejection, save-change behavior and offline/realtime consistency. |
| Console or Settings | Bound controls, artwork and hit testing across window sizes, fallback behavior and editor lifetime. |
| Deployment, dependencies or packaging | Clean build, full library closure, actual minimum-OS execution, package extraction, signatures and source completeness. |

Use generated note/chord exercises or user-provided MIDI for repeatable playback checks. Record sample rate, buffer, registration and machine conditions. Compare PCM exactly when a change is expected to preserve it; document and bound numerical differences when changing a decoder or arithmetic path.

After relevant code changes, run Apple's strict AU validation in both in-process and out-of-process modes, plus a real Logic check for behavior those validators cannot establish. Validate the exact binary being shipped.

Keep QA fixtures, raw logs, sample sets and internal test utilities outside the production repository, as required by [AGENTS.md](AGENTS.md). Build and release automation and public documentation can live here. Future automation must not depend on personal absolute paths or silently assume access to private QA material. Decide how to share a reproducible QA harness separately.

Publish the release notes, platform limits, source archive, build metadata and checksums together. Confirm that the uploaded assets match the validated files. Keep diagnostics user-initiated and redact personal paths; do not add automatic telemetry as part of a debugging feature.

## Next five incremental tasks

- [ ] Add the Settings diagnostics report with version, audio configuration, organ and sample-RAM information.
- [ ] Run and record the post-memory-fix Friesach / Kassel comparison in Logic; add failure counters where they resolve an actual uncertainty.
- [ ] Fix or close the remaining playback issue based on that evidence, with a repeatable check.
- [ ] Complete an older-macOS dependency/build feasibility check and choose the first supported target with available test coverage.
- [ ] Automate the complete release source assembly and package checks; add signing when credentials are available.

After these, choose the next user-facing increment from organ relinking, one missing Console feature or configurable expression CC routing. Introduce host automation once its destination and persistence contract is defined.

Revisit this strategy after each preview release. Update the baseline and completed checkboxes, remove outdated assumptions, and keep the next task small enough to implement and verify independently.
