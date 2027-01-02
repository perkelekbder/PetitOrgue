# Petit Orgue

Petit Orgue is a native macOS Audio Unit instrument that brings GrandOrgue's sampled pipe organs into Logic Pro.

Made by **Yevhenii Zhytniuk**, keyboardist in **IGNEA**.

Load a GrandOrgue `.organ` file, choose your registration, and play or record it from a MIDI track. Petit Orgue uses GrandOrgue's organ engine inside a plug-in, with a native interface for loading organs, switching stops and exposed controls, and adjusting expression.

If you find a bug or have a feature request, please [open a GitHub issue](https://github.com/perkelekbder/PetitOrgue/issues).

If you'd like to support me, check out my melodic metal band, IGNEA. If that's your kind of music, consider [becoming a patron](https://www.patreon.com/cw/helleignea)—you'll also get access to more than five years of backstage content.

Remember, I'm only a cuck coder: I sit in a chair and watch my laptop write code.

## Current milestone

- Native AUv2 stereo instrument for Apple Silicon Macs
- GrandOrgue-based sample playback inside Logic Pro
- Native editor with an organ file picker, stops and couplers grouped by manual, switch controls, and expression sliders
- Select image-based console panels supplied by the organ, with clickable switches, stops and couplers
- Background organ loading with progress and cancellation
- Keep playing the current organ while a replacement prepares
- Save and recall the organ path, MIDI routing, stops, couplers, switches, and expression with the host project
- Let Logic detect unsaved changes after editing a stop, coupler, switch, or expression control
- Efficient 64-sample engine processing with correctly reported host latency
- A 4,096-voice sample pool and stereo floating-point output
- Host offline-render mode reporting, independent of saved organ state
- Organ-dependent audio-tail reporting
- Tested Logic playback, project recall, and offline/realtime bouncing with the bundled demo organ
- Passed Apple's strict Audio Unit validation in both in-process and out-of-process modes for the recorded development build

This is a development build. The interface includes native controls and an initial viewer for organ-supplied console images. Derived stops and couplers are shown read-only. Standard Audio Unit parameter automation is not implemented.

## Connect Logic

### 1. Install the instrument

Download the ZIP or `.pkg` from [GitHub Releases](https://github.com/perkelekbder/PetitOrgue/releases). The v0.1.1 preview requires **Apple Silicon and macOS 27.3 or later**. Earlier macOS versions and Intel Macs are not supported by this binary.

The current development build has broader, provisional compatibility:

| Platform | Support status |
| --- | --- |
| Apple Silicon, macOS 27 | Verified on macOS 27.3 with Logic playback and native host/editor checks. Other 27.x versions have not been independently tested. |
| Apple Silicon, macOS 14–26 | Experimental, unverified support. The AU and its bundled libraries build for macOS 14.0, but execution on these systems has not been tested. |
| Intel Macs | Unsupported. |

Older-macOS testing is deferred and does not block experimental previews. This policy applies to builds made with the isolated dependencies described below; it does not lower the requirements of the existing v0.1.1 download.

Quit Logic and other audio hosts before installing. Use one installation method:

- **ZIP:** extract the archive and follow the user-folder steps below.
- **PKG:** run the installer to install into `/Library/Audio/Plug-Ins/Components/` for all users. Administrator authorization is required. Remove an existing user-folder copy first so only one copy is installed.

To install the ZIP manually:

1. Extract `PetitOrgue.component`, or build it using the instructions below.
2. In Finder, choose **Go → Go to Folder…** and enter `~/Library/Audio/Plug-Ins/Components/`.
3. Create the `Components` folder if it does not exist, then copy `PetitOrgue.component` into it.
4. Open or restart **Logic Pro** so it can discover the instrument.

The preview component is ad-hoc signed; its installer is unsigned, and neither is notarized. macOS may block downloaded software. Approve a download only if you trust the release. No organ sample sets are included. The release also provides SHA-256 checksums and the corresponding source, including bundled dependency sources and build recipes.

### 2. Add Petit Orgue to a track

1. Open your Logic project and create a **Software Instrument** track.
2. Open the track's instrument slot.
3. Choose **AU Instruments → Petit Orgue → Petit Orgue → Stereo**.
4. Open the plug-in window to see the organ controls.

### 3. Load an organ

1. Keep the organ's `.organ` file and its sample folders together in their original layout.
2. Click **Select**, choose the `.organ` file, then click **Load**. You can also enter its path in Settings and click Load.
3. Wait for preparation to finish and the organ name to appear in the footer. Larger organs can take time to prepare; **Cancel** stops a pending load.
4. Enable the organ's relevant switches and adjust its expression controls.
5. Play from your MIDI keyboard or add notes to the Logic track.

The final **Securing sample RAM** step finishes the organ switch and cannot be cancelled.

Open **Settings** in the bottom-right corner for MIDI routing and organ controls. The MIDI Routing section provides manual/pedal and expression destinations for each of MIDI channels 1–16. Choose a destination by name, or choose Disconnected. Expression routing maps CC11 to the selected enclosure, Master or windchest expression control.

Selections take effect on the next audio block and save with the project. Changing a manual destination releases held notes on the previous manual, including notes played by other channels sharing that manual. The initial configuration sends channel 1 to manual 1 and expression index 0, with other channels disconnected.

## Organ compatibility

Petit Orgue loads GrandOrgue organ definition files and their samples. Keep the full sample set available on disk; selecting an `.organ` file alone does not copy its samples into the plug-in or Logic project.

The loader enables GrandOrgue's lossless sample compression by default to reduce RAM use. Compression preserves the loaded sample values and release variants; it does not lower the sample bit depth or alter the files on disk. Loading may take longer. Large sample sets still need enough available RAM for the organ and the rest of the Logic project; memory pressure can cause audio-thread page faults and CPU spikes even with a single stop.

During loading, the engine also attempts to reserve its prepared sample pool in resident RAM. Instances in the same plug-in process normally share a budget of half the Mac's physical RAM. A background replacement can temporarily overlap its predecessor within a ceiling of three quarters of physical RAM; macOS may impose a tighter limit. The editor reports the sample RAM amount and whether residency was secured. Reservations are released when an organ is unloaded or its instance is destroyed.

If a large organ reports that residency is unavailable, unload the previous organ or close unused instances, then load it again. An organ retained during background replacement also counts against the budget. Resident samples avoid sample-paging stalls, but demanding registrations can still exceed the available CPU budget.

The bundled GrandOrgue demo is the reference instrument used for the recorded tests. Compatibility with every third-party sample set and every sandboxed host configuration has not been established. Sample sets have their own licenses and are not automatically covered by Petit Orgue's license.

## Organ loading errors

A failed background load now shows the engine’s error description alongside the Audio Unit error number. Hover over the status message to read the full description. The previous organ stays available after a failed replacement.

`Operation not permitted` means macOS denied the host access to the selected location. Entering a path does not grant file access. If a sample set in Downloads remains inaccessible, copy it with its sample folders into a location Logic can already read, then select the `.organ` file there. A Documents-folder copy of Friesach was used to investigate this case. Sample folders are not copied into Logic projects automatically.

## Playback diagnostics (0.1.2 development builds)

Open **Settings → Copy diagnostics** to copy a report for troubleshooting. It includes the plug-in version, host process, Mac model and RAM, sample rate, host maximum frames per slice, actually observed render sizes, sample-pool residency, voice-pool use and failure counters. A host's maximum slice size is a limit and may differ from the device buffer setting. The host process may be an Audio Unit bridge rather than Logic itself.

Personal file paths, console image paths and raw file-access errors are omitted. The action writes only to the clipboard; nothing is uploaded or added to project state. Review the report before sharing it.

Instance counters start again on Audio Unit initialization, and survive a normal transport reset. Voice peaks and allocation rejections belong to the prepared organ and are shown only when its rendering generation matches the current selection. Queue rejections include capacity and contention; voice allocation rejections can involve release/transition voices and do not directly count missing MIDI notes. Render failures include invalid host requests. Reading diagnostics does not consume the standard last-render-error property.

This first report does not measure callback execution time, CPU usage, output peaks or host dropouts. Copy a report before and after a repeatable test, and record the organ registration, Logic device buffer and whether the Console was open. These distinctions help separate missing input, voice pressure and sample paging from an actual processing deadline problem.

## Stops, couplers, switches and expression

Settings lists stops and couplers grouped by manual, followed by exposed switches and expression controls. Use switches to change the available registration controls and expression sliders to adjust the corresponding enclosures or master expression. Controls derived from other controls are read-only.

If a replacement organ fails to load or you cancel before it is published, the current organ stays available. Click **Unload** to release the selected organ.

## Console graphics

The editor opens directly to the interactive Console, with no header, viewer border or scroll bars. The complete panel scales proportionally to fit the available width and height. A thin footer provides **Select**, **Load**, **Unload** and **Settings**. Select chooses an `.organ` file; Load prepares it. Open Settings to choose another console panel or adjust MIDI routing and organ controls. **Settings → About** shows the plug-in version, author credit, project link, and bundled credits and license notices. The plug-in reads panel backgrounds, button images and positions from the `.organ` file; keep the organ's image folders alongside its samples. Click a switch, stop or coupler to change it. Button images follow the engine's registration, including changes made in **Settings**, and use the same project saving and change notifications.

This first version supports explicit numeric panel dimensions, positioned image controls, PNG transparency, and main or additional panels in the legacy and GUI-element formats. All four panels in the normal-resolution Friesach definition were checked. Panels always fit in full above the footer, with unused space centered around the artwork when the window has a different aspect ratio. Derived controls display their state but cannot be clicked.

Console support is partial: generated GrandOrgue layouts, separate image masks, tiled artwork, text overlays, animated keyboards, pistons, combination systems and graphical expression controls are not implemented. Unsupported elements may be absent; a missing image or an unsupported mask/tile configuration shows a message. A placeholder appears when no compatible panel is found. Use **Settings** for MIDI routing, expression and controls missing from the artwork. Panel selection is local to the editor and is not saved with the host project.

## Save and recall

Save your Logic project to retain the organ path, routing, stop, coupler and switch states, and expression values. Changes to stops, couplers, switches and expression notify Logic that the project needs saving.

Existing project states from versions one through four remain readable. Successfully loaded organs now save version-five state with a durable definition identity alongside the absolute path. That identity is a versioned SHA-256 fingerprint of the exact `.organ` bytes, so an unchanged definition keeps its identity when copied, moved or renamed. It does not fingerprint the samples or prove that two sample libraries are identical. Editing the definition, including comments or whitespace, changes its identity.

The fingerprint is cached during organ preparation; saving state and rendering audio do not read files. Recall of an identified state checks the definition before applying saved controls. A mismatch or load failure leaves the previous configuration unchanged. A state restored before initialization retains its saved identity and registration even if initialization fails. Legacy states and unvalidated file selections remain without an identity until a successful load; reading or upgrading a project does not itself mark it dirty. Version-five states require the updated plug-in.

Organ paths are still absolute. Automatic locating and a registration-preserving **Locate organ…** action are not implemented yet. Selecting and loading an organ is a new load using its default registration. Keep the original project and sample set available when moving them until relinking support is added.

## Polyphony and output level

The plug-in reserves 4,096 sample voices when loading an organ. Each sounding rank, release tail and organ noise consumes a voice; a chord across many stops needs far more voices than its number of keys. The earlier 256-voice prototype limit could drop parts of registrations as release tails overlapped.

Engine gain stays at unity (0 dB). The plug-in preserves floating-point headroom instead of hard-clipping the mixed organ to ±1 internally. Loud registrations can exceed 0 dBFS: lower the Logic channel level or use a gain plug-in immediately after Petit Orgue to keep the final output within range. A larger host buffer helps processing deadlines but cannot fix voice exhaustion or clipped audio. CPU capacity still depends on the sample set, registration, release overlap and sample rate.

## Processing timing

The current build uses the faster 64-sample engine mode. It reports 64 samples of latency to the host (about 1.45 ms at 44.1 kHz), and rounds MIDI and control changes up to the next 64-sample boundary. Rounding can add up to 63 samples beyond that fixed latency. Logic can compensate for the reported latency during playback and bouncing; the MIDI rounding remains.

This replaces the prototype's expensive one-sample renderer to improve playback with larger registrations and overlapping release tails. Organ paths and registrations saved by earlier builds remain readable, but their rendered timing and the engine's block-based fades/modulation can differ from the previous sample-exact mode. Offline and realtime rendering use the same processing mode.

## Bounce audio

Petit Orgue supports offline and realtime rendering. The host can select the standard Audio Unit offline-render mode; both modes use the same audio engine and preserve the same sound. The mode belongs to the host session and is kept separate from saved organ settings. Both modes produced identical PCM samples in the recorded demo-organ comparison.

Logic's **Include Audio Tail** option can still end an export before the organ's quiet decay has finished, despite the plug-in reporting its estimated tail. Set a bounce range with enough time after the final note when you need the complete release.

## Build and run

Building currently requires an Apple Silicon Mac, Apple's command-line development tools, CMake 3.24 or newer, Python 3.9 or newer, and the Homebrew development packages used by the engine:

```sh
brew install cmake pkgconf wxwidgets wavpack fftw yaml-cpp
```

Clone the repository:

```sh
git clone https://github.com/perkelekbder/PetitOrgue.git
cd PetitOrgue
```

The required GrandOrgue and ZitaConvolver source files are included. No submodule initialization, separate GrandOrgue checkout, or sample organ is needed to build the Audio Unit. GrandOrgue is pinned to revision `071ae7840ce3ae10d26c69384899f071653bd9cd`; provenance is recorded in [grandorgue/UPSTREAM](grandorgue/UPSTREAM).

From the project folder, build the component:

```sh
cmake -S au -B build/au-release -DCMAKE_BUILD_TYPE=Release
cmake --build build/au-release --target PetitOrgueAU --parallel 6
```

The resulting instrument is `build/au-release/PetitOrgue.component`. Its required third-party runtime libraries and license notices are bundled automatically. Follow the installation steps above to use it in Logic.

### macOS deployment compatibility

The bundler checks the component and its complete non-system library closure before copying or signing libraries. Every required architecture must be present, and a library cannot require a later macOS version than the component advertises. A successful bundle includes `Contents/Resources/MacOSCompatibility.json` with the inspected requirements. Distribution packaging repeats the check independently and records the result in its build metadata.

Inspect a completed bundle, or check it against a candidate deployment target:

```sh
python3 au/macos_compatibility.py build/au-release/PetitOrgue.component
python3 au/macos_compatibility.py build/au-release/PetitOrgue.component --deployment-target 14.0
```

The second command is a feasibility check and exits with an error when the binaries require a newer OS. It does not change them. To try compiling for an older target, use a separate build directory and set `-DCMAKE_OSX_DEPLOYMENT_TARGET=14.0` when configuring CMake. All bundled libraries must also be rebuilt for that target; changing only the plug-in's compiler flag or editing Mach-O metadata cannot establish compatibility. The current Homebrew libraries require macOS 27.0, so they cannot be used in a macOS 14 build.

These static checks establish declared deployment requirements, not runtime verification. Support on macOS 14–26 is experimental and unverified until installation, playback, editor and recall checks can be performed on those systems.

### Build isolated dependencies for macOS 14

For an Apple Silicon compatibility candidate, build the pinned dependency sources rather than linking to Homebrew's runtime libraries. This path needs Apple's command-line development tools, CMake and pkgconf; Homebrew can supply those build tools. Python 3.9 or newer is required. The source versions, checksums, wxWidgets patch and configure options are recorded in [au/dependencies.json](au/dependencies.json).

```sh
python3 au/build_dependencies.py --work-dir /private/tmp/petitorgue-deps14
cmake -S au -B build/au-macos14 -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DPETITORGUE_DEPENDENCY_PREFIX=/private/tmp/petitorgue-deps14/prefix \
  -DCMAKE_C_FLAGS=-Werror=unguarded-availability-new \
  -DCMAKE_CXX_FLAGS=-Werror=unguarded-availability-new \
  -DCMAKE_OBJCXX_FLAGS=-Werror=unguarded-availability-new
cmake --build build/au-macos14 --target PetitOrgueAU --parallel 6
python3 au/macos_compatibility.py build/au-macos14/PetitOrgue.component --deployment-target 14.0
```

The dependency work directory must have no whitespace. Sources, per-library build logs, installed headers and libraries stay there. Use `--source-cache /path/to/archives` to reuse downloads; every archive and patch is still checked. A matching interrupted build can resume, while a changed recipe or compiler requires a fresh work directory. Keep the completed prefix when rebuilding the plug-in; `/private/tmp` may be cleaned by the OS, so choose a persistent directory for longer-term use.

The builder uses an Apple M1 CPU baseline, targets macOS 14, checks each installed shared library, and writes a source and binary receipt. wxWidgets uses a release build with its Cocoa header configuration because the extracted engine needs its geometry types; the Audio Unit links only wxBase. zlib comes from Apple's SDK and system runtime. CMake restricts dependency discovery to the selected prefix, and bundling checks the receipt and library hashes and rejects external runtime dependencies. The finished component includes dependency provenance and license notices and runs independently of the build prefix.

This produces a build with experimental, unverified macOS 14–26 support; runtime checks have passed on macOS 27.3. It does not install the component or replace a working Logic installation. The public v0.1.1 preview retains its published macOS 27.3 requirement.

The repository contains production sources and build files. To check an installed component with Apple's Audio Unit validator:

```sh
auval -v aumu PtOg PtOr -strict
auval -v aumu PtOg PtOr -strict -oop
```

Run these after copying the built component into your user Audio Unit folder and allowing macOS to discover it. To play the instrument, supply your own compatible GrandOrgue sample set.

### Package a built component

On macOS, create a portable ZIP and an all-users installer from a validated arm64 build:

```sh
python3 au/create_distribution.py build/au-release/PetitOrgue.component --output build/distribution
```

Use a fresh output folder. The script checks signatures, bundled library paths and architecture, and derives the minimum macOS version from the component and every bundled library. It produces an unsigned `.pkg`, a ZIP with installation instructions, and build metadata. It does not install or publish them. A public binary release must also include its corresponding source and the sources and build recipes for its bundled libraries; the release source archive includes those separately from GitHub's automatically generated repository archives.

### Assemble a complete preview release

Use the isolated dependency build for complete release assembly. Commit intended product changes, rebuild the component, then run:

```sh
python3 au/assemble_release.py build/au-macos14/PetitOrgue.component \
  --source-cache /private/tmp/petitorgue-deps14/downloads \
  --verified-macos 27.3 --output build/release-candidate
```

`--verified-macos` records the runtime-tested OS declared by the operator; this command does not run Logic or playback tests. Use the actual tested version. Both installation packages and release notes distinguish that baseline from experimental, unverified older-macOS support. Existing downloads retain their own requirements.

The command creates a ZIP, unsigned PKG, corresponding-source `.tar.gz`, build metadata, `RELEASE.md` and `SHA256SUMS.txt`. The source archive includes the exact tracked product files, vendored GrandOrgue/ZitaConvolver, every pinned dependency archive and patch, licenses and rebuild instructions. Build tools and Apple's SDK/system libraries are supplied separately. No samples, local strategy, QA fixtures or build products are included.

Each AU build embeds `BuildSource.json` before signing. Assembly compares that snapshot with the current checkout, verifies dependency receipts and all source archive checksums, and rejects stale builds, missing sources, altered libraries, sanitized builds and missing license notices. The source cache must contain the archives and patch downloaded by `build_dependencies.py`; assembly works offline and rejects incomplete caches. The packaged ZIP and PKG are extracted locally and checked for signatures, binary/library hashes, architecture and installer minimum OS. The source archive is read back and checked against the build snapshot.

Use a new output directory under ignored `build/` or outside the checkout. Final artifacts appear only after all checks pass; existing outputs are never replaced. A clean working tree is required by default. For development validation, `--allow-dirty` permits tracked edits and marks the output **local QA only**; new product files must still be staged before building so the snapshot includes them. A build made before a commit may be used after committing if its source bytes match exactly; both build-time and release commit information are retained.

This command neither installs the AU nor creates a GitHub release. It preserves the current signing status: ad-hoc component, unsigned installer, no notarization. Publishing, Developer ID signing and notarization are separate steps.

## Share with friends

Share a compatible component together with its license notices and access to the complete corresponding source, or share this repository for friends who want to build it themselves.

Keep organ sample sets separate and respect their individual licenses when sharing them. Logic projects currently refer to sample sets by their location on disk.

## License

The combined Petit Orgue Audio Unit is licensed under the [GNU General Public License, version 3 or later](LICENSE). GrandOrgue is GPL-2.0-or-later, and the linked ZitaConvolver code is GPL-3.0-or-later. GrandOrgue's original license and ASIO/VST exception are preserved in [engine/LICENSE](engine/LICENSE); that exception does not cover ZitaConvolver or other separately licensed dependencies.

Petit Orgue is derived from [GrandOrgue](https://github.com/GrandOrgue/grandorgue). Original copyright notices and [contributor credits](engine/UPSTREAM_AUTHORS) are retained. Commercial distribution is permitted under the GPL; distributed derivative works must meet its license and corresponding-source requirements. Third-party libraries and organ sample sets retain their own licenses.
