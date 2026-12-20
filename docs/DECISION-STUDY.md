# Studying depth continuity offline

The [decision reader](../src/apps/decisions.cpp) can replay the same probes through
seven combinations of three experimental rules. Enable the study explicitly.
The study leaves the sensor, its vote history and the ordinary replay unchanged.

```powershell
cmake --build build --config Release --target sj3d_decisions
.\build\Release\sj3d_decisions.exe --study first.log second.log
.\build\Release\sj3d_decisions.exe --study --details first.log second.log
```

Use engine logs with geometry records, monotonic submission ticks and depth
signals. Compare joined counts with the probe counts first. Missing signals
break experimental continuity. Older logs can be unsuitable. Cross-token
memory additionally needs the incident lifecycle stream.

## Bottom-left contours in preview 12

Keep Frame Generation off for comparison. Move the camera slowly past a
detailed surface, hold still for a moment, then turn the other way. Include
a fade if possible. No capture hotkey or profile change is necessary.

```powershell
.\runtime\sj3d_decisions.exe --reacquire --details engine.log
```

The optional Direct3D 12 channel writes `Depth corner` after the live vote.
It uses the completed survey readback and keeps two small patches in memory.
Only counts and probe identifiers reach the engine journal. There is no
additional GPU pass, fence wait, image file or change to the picture ABI.
A previous engine cannot record this stream. Earlier logs still replay.

The region is the bottom-left 80 by 60 samples of the 320 by 180 grid.
In depth coordinates it is bit 0x100 upright and bit 0x001 when flipped.
The observer counts depth boundaries with a sharp colour edge, including
those a native alpha mask would hide. Covered stencils are excluded from
the motion comparison. A cross-queue copy in Hellraiser has composite
colour only. Missing alpha says nothing about the presence of UI.

The reference is the preceding usable probe on this route, possibly many
originals earlier. A change of token, resource, Z convention, orientation,
generation, alpha availability or capture epoch resets the comparison.
Duplicate ticks, intervals above 100 ms and blocked probes cannot
supply motion evidence. A featureless fade clears the reference.

* **alpha-overlap** means at least two thirds of matched contours touch a
  native mask. It measures overlap, including the two neighbouring taps.
* **screen-fixed** favours a HUD explanation. A sharp colour transition
  stayed at the same pixels as the depth underneath changed.
* **tracks-depth** favours scene geometry. A matching colour transition
  moved with a unique signed depth edge by one to four grid steps along
  its normal. Both disappeared at the old location.
* **unknown** includes a static scene, insufficient support, mixed evidence
  and large or ambiguous displacements. Either motion hint needs at least
  eight displaced samples, at least a third of matches displaced, two
  thirds agreeing and no more than one sixth favouring the other hint.

The reader checks the picture, submission tick, resource, token and
orientation. Inspect lost, invalid and unjoined counts before interpreting
a run. Candidate hints use only the matching depth cell. A motion hint
does not identify a game layer with certainty and never counts as a
synchronised clean image in the recovery experiment.

## What the numbers mean

* **Recorded** counts the logged validated and uncertain states.
* **preview.10** reconstructs the reference decision using the existing track
  logic and logged spatial votes. Compare the study's differences with the
  build that wrote the log. The separate ordinary signal replay uses the
  earlier rule without signal support for its own comparison.
* **Extra** counts recorded probe instants where a variant would retain
  confidence after the reference withheld it. The variants only add decisions.
  Their votes never feed back into the reference. The probe schedule, candidate
  selection and available comparisons remain those of the recorded run.
* **From sparse depth** counts additions comparing the current depth with the
  previous sampled original. Once stereo stops, that sample may be many
  originals old. **SRM-adjacent** repeats the full study allowing only evidence
  from the immediately preceding original at each added decision.

With `--details`, `reference` is the recorded comparison picture (zero if
absent), `common` is the intersection of three regional masks, and `extra`
lists the variants that changed the decision. A nonzero intersection alone
does not qualify a sample. The study returns a failure if it trusts a
featureless probe. It cannot verify stereo quality or count displayed frames
between probes.

## Three rules, one set of observations

The [study](../src/apps/continuity_study.h) requires fresh probes at most
100 ms apart, consistent orientation, no competing selection, at least
95% stable depth and 60% retained edges. It also checks overlap, HUD coverage,
directional lead, local contrast and sample counts. A missing comparison,
featureless image, explicit GPU failure or loss of the tracked resource
ends an extension. No rule recycles a previous depth image.

| Rule | Evidence required | Effect |
| --- | --- | --- |
| S · Spatial persistence | Two or more common regions across three clear probes spanning at least 120 ms on the same track | An established track can receive one 250 ms extension. |
| R · Renewal | Fresh evidence from the immediately preceding original, or a matched previous probe with S currently satisfied when S is enabled | A still active extension can move forward by 250 ms from the latest proof, without changing the last real vote. |
| M · Resource memory | Same resource and birth tick, dimensions, format, MSAA, queues, Z convention and orientation on the saved cross-queue path | A new token can recover within 250 ms of a positive proof on the old track. |

M requires a delivered depth, a matching submission stamp on the new token
and a later GPU receipt for that submission with an advancing success counter
and no mismatches. Two clear observations on the new token must share a
region and include a global match. Future receipts cannot authorize an
earlier handover. The [tests](../tests/test_decisions.cpp) also cover a fade
while an extension is active, even with stationary depth and matching regions.

## Passive observation in preview.11

Use the matching D3D12 capture add-on and engine. The journal includes
`Depth passive` rows after completed geometry measurements. Run the same
`--study` command to see a **Passive D3D12** summary ahead of the simulated
variants. Older logs still work without this section.

The [observer](../src/addon/continuity_observer.h) reads the actual vote and
the current signal accepted for that probe. Its two private windows share
the offline SR rules. It cannot change a vote, request a measurement, keep
a render target alive or publish a frame. The transport is a separate
bounded channel. A slow reader can lose rows without blocking the producer.
Resource memory remains an offline experiment.

| Journal field | Meaning |
| --- | --- |
| `live` | Actual trust at completion. Use the DXGI history for what was shown. |
| `persistent`, `common` | Spatial check and intersection of the last three 4 × 3 masks. |
| `extra` | The SR window would extend trust on a probe the live validator withheld. |
| `strict` | An independent SR window would extend trust using adjacent depth only. |
| `adjacent`, `reference` | Whether this comparison uses the preceding original, and its actual reference number. Zero means no reference. |
| `action`, `check` | SR window transition and evidence check. An unavailable measurement clears both windows. |

Match picture, token and tick within one session. Full-precision live signals
precede the optional next-colour mask used for the later report. Rounding,
missing signals, resets and the recorded delivery schedule can all affect
the offline reconstruction. A single adjacent observation after sparse
renewals does not establish that the strict window would still be alive.
Compare **SR** to **SR extra**. The offline **SRM-adjacent** additionally
includes memory and is a different control.

## Reacquisition after a loss

The [offline recovery experiment](../src/apps/reacquisition.h) uses the same
reference as the continuity study. Build the reader from this checkout.
The executable shipped with preview.11 predates this option.

```powershell
.\build\Release\sj3d_decisions.exe --reacquire --details first.log second.log third.log
.\build\Release\sj3d_decisions.exe --reacquire --layers .\layers one-session.log
```

`--reacquire` includes the usual study. It reports three separate comparisons.

1. **One cell.** A previously trusted route loses confidence. Start a new
   streak on that same token, depth resource and orientation within 1,800 ms
   of trust. Require exactly one unchanged 4 × 3 cell, an aligned score of
   at least 0.20, a directional lead of 0.12 and the shared continuity checks.
   At least four observations must span 250 ms, with gaps of at most 100 ms.
   Require a fresh global vote in the streak, before the original 1,800 ms
   deadline. That vote expires after 1,800 ms unless another global match
   arrives. A regional match cannot renew the global vote. These thresholds
   are experimental. A candidate is a probe worth inspecting.
2. **Scene or overlay.** Independently repeat the streak using only cells
   corroborated on the same original after removing interface pixels. The
   same cell must still match in the same orientation. A match lost on
   removal is HUD-dependent. Missing evidence, contradictory planes or a
   composite-only capture leave the origin unknown and break this stricter
   streak. The global HUD percentage cannot identify individual cells.
3. **Equal ticks.** Repeat SR in original picture order. Two distinct
   consecutive originals with the same timestamp can preserve an existing
   window once if the latter references the former at zero elapsed time and
   still passes all the evidence checks. This adds no elapsed time, vote or
   extension of the deadline. A second tie in a row ends the window.

For optional layer analysis, supply a single session and a directory of
matching native `.sj3d` frames. Use the decimal filename
`<picture>-<tick>-R<resource>-T<token>.sj3d`. Each file must contain the
corresponding final image, depth and either a clean image or a native alpha
layer. The caller must know the original identity. The frame format itself
does not carry these identifiers. The reader checks depth dimensions and
recomputes the region mask from image data. Invalid files or a size mismatch
fail the run. A missing file leaves the probe unconfirmed. Standard logs
alone carry no per-cell HUD mask. This experiment records no new images.

### Three Hellraiser runs, 14 December 2026

All columns count probe instants. The SR columns measure extra trust over
the preview.10 reference. The candidate columns measure a separate restart.

| Start | Probes | SR | Ordered SR | One-cell candidates | Confirmed after HUD removal | Trusted dark probes |
|---|---:|---:|---:|---:|---:|---:|
| 20:09 | 161 | 0 | 0 | 0 | 0 | 0 / 12 |
| 20:33 | 215 | 44 | 44 | 0 | 0 | 0 / 3 |
| 21:01 | 276 | 1 | 2 | 22 | 0 | 0 / 14 |

During the third interruption of the final run, the bottom-left cell
(`0x100`) qualified from 10696 through 10888, spanning 1,687 ms. The global
vote at 10685 had expired by 10897. All 22 comparisons used sparse depth
and lacked synchronized layer captures. Their origin remains unknown. The
clock control adds 12112, before the fifth interruption. Depth evidence
already fails at 12114, before flat output begins at 12120.

The three endings contain 28 dark probes. One additional dark observation
occurred at startup. A separate control transplanted the measured fade at
19217 into an active synthetic recovery at 10780. Trust stopped on that
very probe even with stationary depth and an unchanged regional mask.
These results establish no saved display time.

## Earlier continuity comparison, 14 December 2026

Both runs used 1080p24 frame packing with frame generation disabled.
The counts below refer to probes. The private logs are excluded from the repository.

| Run | Joined | Recorded | Reference | S | R | SR | M | SM | RM | SRM | SRM adjacent |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 20:09 · preview.9 | 161 | 78 | 87 | +0 | +0 | +0 | +0 | +0 | +0 | +0 | +0 |
| 20:33 · preview.10 | 215 | 68 | 68 | +4 | +4 | +44 | +2 | +6 | +6 | +46 | +1 |

On the earlier run all nine persistent samples already had reference trust.
On the later run SR adds 44 successive observations from picture 19143 to
19549. At 19558 retained edges fall to 57%. M adds pictures 19622 and 19631
before retention falls to 56.8% at 19641. Only one of the 46 additions has
adjacent depth. The others compare originals 9 to 12 pictures apart.

All variants withhold trust on the 11 and 3 final featureless observations
and one additional startup observation. A separate stress test replaces
only the brightness, contrast and alignment evidence at 19301 with the fade
at 19217 in the earlier run. The extension ends at 19301 even with the
original depth and regional masks intact.

Treat SR as a candidate for an observation-only comparison against adjacent
originals. The two brief M additions could introduce another visible switch.
Neither replay establishes a reduction in visible interruptions.

## Direct3D 12 survey grids (preview 13)

The add-on forwards a completed 320 x 180 survey after the real vote when its
identity, epoch and current signal agree. Expired and unpaired probes are
excluded. The game never waits for the reader. A separate bounded channel
holds eight grids. An engine worker checks the native centre against the
original edge count and both scores. Read the final checked, invalid, missed
and saved counts before interpreting the sample. Join by session, picture,
tick, resource and token. Journal order can differ between channels.

Each "Depth contrast" line gives the native and sampled DXGI formats, engine
colour space and raw ReShade colour space. The latter can be unknown even
when the engine falls back to SDR. RGB is already clamped and quantized to
8 bits per channel. A grid cannot reconstruct the original transfer curve
or establish which depth buffer was correct on its own.

C, L, R, U and D report an edge count and two upright+flipped pairs, absolute
then relative. The four controls sample depth one cell left, right, up and
down with boundary clamping. The mask and colour stay fixed. For edge
contrast E and A = 0.375 times the sum of the two neighbouring contrasts,
the native contribution is clamp((E-A-6)/42,0,1). The experimental one is
zero below E=3, otherwise max(0,(E-A)/(E+A)). Both use all accepted depth
edges as the denominator. The two margins subtract the strongest axial
neighbour from the centre in the submitted orientation. They are unavailable
if any position has fewer than 100 edges. A positive peak is a clue only.
The existing 160 x 90 "Depth signals" measurement is a separate observer.

Grid files are off by default. To enable them for a single launcher process,
set SYPLAY_GRID_SESSION to the exact game executable basename including .exe
in that process environment. The selected --session must match it. A direct
engine invocation can also request --depth-grids. Hidden test sessions
never save. Grid files sit beside engine.log in the captures folder.
Packaged installations use %LOCALAPPDATA%\SyPlay3D or the earlier
%LOCALAPPDATA%\SyPlay 3D folder if that is where the settings live.

~~~text
captures\DepthGrids\session-<producer>-<generation>-<start-tick>
~~~

The limit is 48 files (about 42.2 MiB) per session. Markers include the last
live survey, start of non-live sampling, samples around 250, 1200 and 3000 ms,
the last refusal before a first vote after at least three seconds, the first
vote, the live return and a dark control. Repeated markers
on one picture share a file. These are survey states. Use "Depth lifecycle"
to identify interruptions actually displayed. Missing data breaks continuity.
The grid and the optional HTML can show private on-screen content. Keep both
local unless you intentionally choose to share them.

~~~powershell
.\runtime\sj3d_decisions.exe --grids "FULL_SESSION_FOLDER" --html "new-review.html"
~~~

Omit --html for numeric output only. The reader checks the version, exact
length, checksum, identifiers, native score and ordering. The HTML embeds
the sampled colour and a log-scaled depth preview aligned to the recorded
orientation. Its gain control changes only the preview. Neither the file
reader nor these scores can change a live decision.

## Relative contrast and route events (preview 14)

"Depth contrast" keeps the preview 13 layout. "Depth relative" adds one
line for each checked grid with the same picture, tick, token, resource,
generation and epoch. The worker recomputes spatial evidence independently
on the full grid and outside the right half of the bottom fifth of the
displayed image. This experimental mask removes 10 percent of the frame.
It tests dependence on a foreground object in one specific area. It cannot
identify the foreground in general. Invalid depth samples suppress edges at
the mask boundary. Native alpha exclusions still apply.

Each pass reports both orientations, two 12-region masks, tile counts and
an isolated vote (+1 upright, -1 flipped, 0 absent). The spatial rule uses
a fresh reference with no learned samples. The eight neighbour entries
give edge count and relative score in the submitted orientation, ordered
left, right, up, down, upper left, upper right, lower left and lower right
in depth coordinates. Each shift is one cell. The centre minus the best
neighbour is margin8. It is NA if any of the nine positions has fewer
than 100 edges. An aligned pass has a vote in the submitted orientation
and a positive margin. "both 1" requires both passes to align. Inspect
dark controls even when both pass. No value on this line can change
trust, renew a track or schedule a probe.

Use --grids on old or new .sjgrid files to obtain both lines and optionally
an HTML review. The log reader keeps short expired records without using
their wall-clock time as a device tick. These records still break evidence.

"Depth route" events have their own bounded D3D12 channel. Look up events
by session, engine generation and token. Each begin records numerical
resource and queue identifiers, capture site and Z direction. A route can
end on a rejected or missing candidate, a source, queue, output or size
change, a receipt mismatch, a hold timeout, a reset or resource destruction.
Where available, the exclusion mask and rejection text qualify that event.
A local route can also age out. A change of token never inherits proof.

For stamped copies, first-verified records the first completed successful
GPU check observed. An end event includes the highest verified submission
picture and its stamp known at that moment. Zero means no confirmed stamp
was available. A receipt that finishes after retirement is reported under
its original token, with resource and queues zero when no longer tracked.
A mismatch or cancellation is separate from success. Event picture is
the observation boundary, receipt picture is the submission. Transactions
can finish out of order. An absent final event, observer-capacity or a
missed channel entry leaves an incomplete history. The observer retains
up to 64 tracks and never waits for a slot. No submitted proof by itself
establishes geometric agreement or authorizes a transfer of trust.

## Passive recovery and decision clocks (preview 15)

The engine keeps the two preview 14 measurements. A worker computes a
third line, "Depth wide", only searching when both local tests pass.
The independent passes use the full frame and the same lower-right
exclusion. Each searches every noncentral integer offset in the square
from -8 to +8 cells. The depth coordinates clamp to the grid. Colour,
alpha and the visible exclusion stay fixed. For each pass, dx/dy/score
identifies the strongest challenger and min gives the smallest number of
edges among the 288 challengers. Skipped scores are -1. A centre mismatch
invalidates a search and breaks the recovery history.

"peak2d" compares both centres strictly against both maxima. "frame"
requires at least 100 edges at every full-frame offset and a full-frame
win, in addition to the two local tests. "strict" also requires that
support and a win outside the patch. A maximum inside this bounded search
cannot prove synchronisation. Large shifts and similar geometry from
other times can still pass. The offline --grids reader returns all three
spatial lines for each saved grid, including older captures.

"Depth assist" uses the continuous grid stream. Its anchor is the last
observed validated live vote on the same route. After live trust is lost,
local and strict count consecutive passes within less than 1,800 ms of
submission time. Each first flag marks the first triplet in this loss.
Active trust clears the counters. A new route, resource, generation,
epoch, format, dimensions, orientation, unordered input, dark reading,
invalid grid or channel gap clears the anchor too. A missing readback
is signalled as a sequence hole. The counters never issue a live vote,
move a timer or request a probe. Selected archive grids cannot reconstruct
a streak. Use the complete engine journal to study these flags.

"Depth trust" shares the version 2 route channel. For phase observe,
probe identifies the original picture and picture identifies the processing
frame. submitted_ms and decision_ms use the high-resolution survey clock
at the corresponding publish calls. Compare decision_ms with the prior
base_ms and support_ms deadlines. deadline_ms is their maximum, conditional
on continued delivery. next_ms is the post-decision deadline. A negative
value indicates absence. For phase choose, an admitted route lost trust
during selection between completed observations. There is no probe for
that event. The separate tick is a coarse journal timestamp and must not
be subtracted from the high-resolution clock. No native handles are
logged. Losing diagnostics has no effect on validation.

For the previous "no current scene" route-ending detail, the observer now
distinguishes an earlier resource exclusion, "no scene selected" and
"scene saved before clear". This describes the scene picker, independently
of the cross-queue capture site's own saved copy. Receipt attribution and
the live rejection rules are unchanged.
