# Desktop observer and player selection

Updated 2026-12-22.

## VR hand poses

`BP_VRPlayer` owns one Palm Animator per hand. Each has a Manny hand preview,
a free pose slot, channels and a Grab fallback for the free thumb. The shared
`ABP_LocomotionReworked` uses two independent linked instances of
`/Game/PlayerAnimation/Hands/ABP_Palm` tagged `LeftPalm` and `RightPalm`.
Keep those tags when editing the graph. The linked nodes affect only the
19 finger joints of their respective hands. They use Manny's reference offsets
to remove locomotion animation drift at the metacarpals. The wrist follows IK.

The left and right [hand previews](../../../Content/PlayerAnimation/Hands)
contain the corresponding LOD0 surface and a short cuff from the VR player's
`SKM_Manny`. Both retain the complete `SK_Mannequin` reference skeleton and
the original skin weights, including forearm influences. The preview and body
match under the same final bone transforms. The static item viewport has no
live elbow tracking or character post-process to drive wrist corrections.

Free hands and item sockets can keep their channel bindings, masks and modes
while animation slots are empty. Until a base is assigned,
a free hand passes the incoming body animation through. Desktop players
always pass through the incoming finger pose. Author new clips on `SK_Mannequin`.

### Fit a new grip

1. Select the **Interaction Point Socket** component in the item Blueprint.
   Set **Hand** and choose `SKM_MannyHand_Left` or `SKM_MannyHand_Right`
   for that side. Position the component under the intended interaction
   point. The mesh stores its own wrist offset. Keep the socket pivot at
   the grip and use a separate socket for each side.
   The open pose window follows location, rotation and scale when you finish a
   Blueprint viewport drag or commit a value in Details. Blueprint Undo and
   Redo also update placement in Edit and Preview. An unfinished drag leaves
   the last placement visible. Save your pose work before compiling or changing
   the component structure. Compilation reloads the bound animation.
2. Assign a non-additive Anim Sequence on `SK_Mannequin` as **Base Pose**,
   or choose **Edit Hand Pose** and start from **Base**. Author the complete grip
   here. Attachment blends into that first frame even with zero channels.
   Leaving the socket base empty preserves the free-hand result.
3. For a responsive grip add a channel, select its fingers, then assign that
   hand's Boolean or Axis1D **Input Action** and optional Boolean **Touch Action**.
   Use actions with continuous mappings in the active context. A threshold
   trigger can hide low values. An action can drive multiple disjoint masks.
   Overlapping fingers stay at base. Check diagnostics in the grip window.
4. Choose **Pose Weight** for a simple curl. The optional **Touch Pose** supplies
   contact and pressure blends to the last frame of **Animation**. Without
   a touch pose the curl starts at base. Choose **Sequence Time** to sample
   **Animation** from the first frame at contact to the last at full pressure.
   Any positive pressure requests contact even without a touch sensor.
5. In **Edit Hand Pose**, choose **Base**, **Touch Pose** or **Channel**.
   Static poses have one editable position. For an interpolated **Sequence Time**
   motion, enter **Target intervals** beside the timeline and choose a command.
   **Extend** keeps all existing frames and holds the last pose through the added
   range. **Rescale** spreads or compresses keys across the new range. Rescaling
   from 1 to 20 moves the end key to frame 20 and gives 21 samples, frames
   0 through 20. Use 19 intervals for exactly 20 samples. Changing the number
   alone leaves the clip untouched. A collision between two keys of one bone
   cancels the operation and identifies the source frames. Frame rate
   stays fixed. Older frame-local clips and clips with additional timed data
   keep their normal editing options and cannot be resized here.
6. In **Edit**, pick a joint in the **Bone Tree** on the right. Dimmed bones
   are outside the target or cannot be rotated. Use the viewport gizmo or the
   local rotation fields. Changing joint or frame, entering **Preview** or saving
   records a pending rotation in the working copy. **Set Key** can also pin an
   unchanged rotation. Scrubbing alone adds no keys.
7. Drag the playhead below the viewport, enter a frame or click a diamond.
   **Hand** summarizes keys across the active mask. The lower row shows the
   selected joint. **Delete Key** removes only its current key. **Undo** cancels
   a pending rotation first, then reverses the latest key operation.
   **Ctrl+Z** does the same once per press in the active Edit Hand Pose window.
   Undoing a resize also restores the original cursor, keys and pending rotation.
   While typing, it undoes text edits. In **Preview** or with an empty pose
   history, it leaves the pose and Blueprint alone.
   **Discard** reloads the bound animation. Closing drops unsaved edits.
8. A new **Interpolated** motion starts and ends at the initial pose unless those
   frames have explicit keys. **Extend** remembers the previous final pose
   without adding visible keys. Key the last frame to keep the finger curled at
   full pressure. **Frame by frame** preserves neighboring samples in older
   clips. Deleting a key there restores the original rotation at that frame.
9. In **Preview**, combine pressure sliders and touch checkboxes. **Reset
   preview** clears them. Return to **Edit** to resume at the same joint and
   frame. **Save As** suggests an editable name based on the socket and target.
   For `GripHandleRight`, **Base** suggests `AS_GripHandleRight_BasePose`.
   Channel numbers start at zero and match the buttons. **Channel 0** suggests
   `AS_GripHandleRight_Channel0Pose`. On a socket with a second channel,
   **Channel 1** uses the suffix `_Channel1Pose` and its **Touch Pose** uses
   `_Channel1TouchPose`.
   Choose an unused path. Only the selected property gets the new clip.
   Save the item Blueprint to persist that binding. **Update original** writes
   to the existing animation for all its users, including length-only changes.
   Either save clears local undo. A failed write keeps the working copy for retry.

On `BP_SemiAutoRevoler`, `GripHandleRight` gets its grip from the existing
Base Pose. Its only channel is the index motion. Both sides retain their index bindings.
Reuse these channels when assigning new clips. The free hand maps the three lower
fingers to Grab, the index to the action axis and the thumb to stick touch.
With no supported binding the thumb follows Grab. Tune controller profiles
and contact, withdrawal, instant pickup and release times under **Project
Settings → Game → Hand Poses**. Normal pickups follow the attachment progress.
Remote hands use only the free and held bases from existing replicated grip
state. No finger input is sent to other players.

## Current desktop player

`AFlatScreenPlayer` derives directly from `ABasicPlayer`. Its configured asset is
`/Game/Player/BP_FlatScreenPlayer`. It shares the Manny mesh, locomotion actions
and landing curve with `BP_VRPlayer`. Both use `ABP_LocomotionReworked`.
VR measures its standing and crouching eye heights from `AS_Neutral_Pose`
and `AS_CrouchLF_Pose` in [LocomotionReworked/Poses](../../../Content/PlayerAnimation/LocomotionReworked/Poses).
The three aim sweeps and the `AO_Normal` preview also use `AS_Neutral_Pose`.

Select **Legs IK** in either player Blueprint to tune that pawn independently.
**Limits** controls maximum foot height difference and leg reach. **Support**
controls the stationary speed and surface and sole tolerances. **Footprint**
controls the box and sweep distances. **Interpolation** sets foot and pelvis
speeds. **Pose** sets the pelvis offset. The two Blueprints inherit the
`LegsIKComponent` defaults in `Config/DefaultGame.ini` until overridden.
The legacy `BodyIKHelper` has its own settings. The visual height limit does
not change the movement component's step height.

The moving solve follows the centered animated foot in XY. Each foot gets
one oriented box sweep. A walkable surface can support a foot. A side face
only provides clearance and retains that foot's last filtered ground height.
The split guard suspends terrain above 53% of the shorter leg for VR and
65% for Flat. At rest the lower valid surface sets the support height.

**Project Settings → Game → Locomotion → Foot Support** controls transfer timing.
The animation instance reads `FootSupportBalance` from the clips contributing
to the current pose, with `BodyPosition` as a fallback per clip. Missing tracks
carry no weight. Authored zero keeps its weight. A foot releases on leaving
the scaled 1 cm band or after rising and unloading for **Support Release
Seconds** (0.020 s). Landing requires a level or descending sole in the band
after rearming above it. At release, the previous solved toe height eases
toward the animated lift over support. The higher of this request and box
clearance sets the swing target. The last filtered world Z advances toward
the new target once per update at the pawn's foot rate. The rig then limits reach to 99%.
The target can lag the surface. Both feet can slide during stance.

Each leg uses its filtered ankle height to propose a reachable pelvis height.
The same range constrains the mix during stance, with full influence at half
load. The final grounded request includes the scaled Stride offset and reach
correction. Each update closes `clamp(dt × pelvis rate, 0, 1)` of the gap
from the previous applied world height. The same history covers starts,
stops, reversals, loss of a surface and recovery. The incoming animated root
keeps its motion relative to the mesh. The spawned Flat profile uses foot
and pelvis rates of 15 and 13. VR uses 20 and 17.

The terrain shift in source frames is the negative signed angle between
walkable contacts along travel divided by **Support Degrees Per Frame** (10).
It eases at the pelvis rate, returning toward zero during a side contact.
A sustained 30° ascent delays the balance by three frames. The same descent
advances it by three. **Support Offset Frames** adds a manual shift immediately
and defaults to zero. Only the sampling time for load sharing changes.
Contact detection, clip playback and events keep their original timing.

For local VR, the Body rig aligns `VRViewPoint` and the camera to
`ViewSupportZ + min(TrackedEyeHeight, StandingEyeHeight)` in world units.
The accepted standing calibration limits height above the smoothed support.
At rest, the pelvis can take part of the eye adjustment within leg reach.
During movement its share eases to zero. The torso takes the remainder in
the current frame so tracking stays responsive. The view uses the original
unshifted animation curve and follows terrain at the pawn's pelvis rate.
On a continuous ramp the support follows the plane under the character center.
On steps it follows the boxes and weight transfer in both directions. The camera
moves the shared tracking origin once before physics. Repeated camera reads
preserve this height. A missing solve or invalidated sample falls back to the
published socket. Capsule collision still limits movement and expansion.
The head and camera can intersect low overhead geometry until the separate
[clearance work](../../../PROJECT_CONTEXT.md#validation-and-open-work) is complete.

### Grounded gait

Open **ABP_LocomotionReworked → Class Defaults → Play Rate Settings** for
both VR and Flat. C+ uses actual horizontal speed divided by character scale.
Standing blends from walk at 150 cm/s to **Full Run Speed** at 300 cm/s.
**Walk Run Half Life** is 0.08 seconds. Zero applies the target immediately.
The speed curves control Stride below the blend and above it. At and above
the 350 cm/s run reference, extra speed increases cadence. Jump keeps its
binary selection at the walk reference. At rest playback stops immediately.
Stride and WalkRun decay independently, even while the ground players are
idle. A quick restart or reversal keeps the remaining step. Reinitialization,
teleport, rescaling and fully inactive ground players in flight clear history.

The directional states can overlap. The animation proxy gathers all uses
of each cached direction before Unreal chooses the strongest one for update.
The distance calculation uses the resulting weights and the rendered stance,
including the walk-only crouch branch. Lowering the head already reduces the
movement limit. The calculation uses measured velocity once, even during braking.

The twelve ground Blend Spaces share the full forward walk period and have
no additional axis smoothing. Each moving clip contributes its original
sequence duration divided by the absolute sequence rate times the matching
speed reference. Pose samples contribute zero distance. When replacing a
clip, set the Blend Space sample rate to that original period divided by
the common period. Keep the existing triangle diagonal and sync markers.
Standing and Crouch share Stride and playback rate. Divide scaled speed times
the common period by the distance achievable with the final Stride and current
WalkRun, direction and posture. **Max Play Rate** caps this multiplier at 3.0
by default. At the cap, nominal cycle travel may fall short of pawn travel.
This can increase visible slip. Movement speed and the next step are unaffected.

`/Game/PlayerAnimation/Curves/C_StrideScaleBySlope` limits the target Stride
to 1 at 0°, 0.82333333 at 15°, 0.58666667 at 30° and 0.42 from 45° onward.
Linear interpolation gives 0.53111 at 35° and 0.47556 at 40°.
Shorter steps pass through. The angle follows horizontal travel over the face
under the mesh pivot. Uphill and downhill share the same response. Contour
travel or missing grade removes the restriction. **Stride Half Life** sets the
response to the final target, the smaller of the level solution and the current
grade limit. Each update closes a fraction `1 − 2^(−dt / half-life)` of the
remaining gap in either direction. The default is 0.06 seconds. Zero applies
the target immediately. The step can briefly exceed a new limit at slope entry.

The [editor bench](../../../Scripts/LiveGait/LiveGait.cmd) retains the four
historical signed-axis variants. Its preset is local to the bench. The
Comparison automation test also records the current gameplay graph.

The existing GM_VR retains BP_FlatScreenPlayer as its Default Pawn Class fallback
and selects a configured VR/Flat Blueprint per connection. It retains
BP_VRController, which still installs IMC_VR for local players.
The desktop pawn uses IA_Walk and IA_Jump in IMC_VR. The WASD sprint input uses
IA_KeyboardWalk and IA_KeyboardSprint in the same context. Press Left Shift
while moving forward or sideways to sprint. The sprint persists after release
until desired speed falls below the walking limit or the input enters the rear
sector. Movement uses Project Settings > Game > Locomotion with per-pawn overrides.
MouseX / MouseY are bound directly in the
desktop pawn for yaw / inverted pitch; MouseSensitivity is editable. IA_Turn's
VR snap-turn handler and grab actions are not bound by the desktop pawn.

The desktop SpringArm keeps its 300 cm length and 60 cm vertical offset.
Its pivot follows the capsule in XY. In Z it follows the mesh's `root` bone
after Body IK, measured from the mesh's initial offset below the capsule center.
The arm applies this displacement before the collision sweep in the same frame.
Control rotation drives the camera. Capsule yaw follows the controller
while capsule pitch and roll stay upright. Standard ACharacter/CMC
replication handles desktop movement and rotation, including the sprint flag
carried by the shared player movement component. No XR tracking, room-scale
movement, controller simulation or VR pose replicator is installed on this pawn.

The native Hands IK helper is inactive. `IsTrackedIKEnabled()` gates the rig's
tracked hand, clavicle, spine, and head branches during evaluation, restoring
authored flags afterward. Leg IK and animation remain enabled for the desktop
player.

`Scripts/ConfigureFlatScreenPlayer.py` reproduces the two Blueprint changes through
the editor API. It saves only BP_FlatScreenPlayer and GM_VR. The current
default_map has no world GameMode override and therefore uses the configured
global GM_VR. Other maps, explicit game URL overrides, placed auto-possessed
pawns and editor spawn options can override the ordinary spawn path.

## Automatic VR / desktop selection

UPlayerModeLocalPlayer is configured as the engine's LocalPlayer class. Auto is
the default in Config/DefaultGame.ini. Restart an already running editor after
changing the configured LocalPlayer class. At login, Auto selects VR only if the
window's viewport has active stereo rendering and the XR system allows tracking
for that world. Otherwise it selects Flat. A connected headset alone does not
select VR, and transient tracking-pose validity does not change the chosen mode.

The world-specific UE check restricts shared-runtime VR Preview to its primary
PIE instance; other windows stay Flat. No headset means Auto stays Flat. Starting
the application in VR still requires the normal VR launch mode/runtime; forcing
a pawn mode does not enable or disable stereo or the headset itself.

Debug controls:

| Control | Effect |
| --- | --- |
| `-PlayerMode=Auto` / `-PlayerMode=VR` / `-PlayerMode=Flat` | Initial override for this process, applied before the first login. Useful in standalone/additional launch parameters. |
| `Player.Mode` | Console query: prints this window's override and resolved mode. |
| `Player.Mode Auto` / `Player.Mode VR` / `Player.Mode Flat` | Updates only this LocalPlayer's in-memory override for its next login. |
| `SetPlayerModeOverride` / `GetResolvedPlayerMode` | Blueprint API on UPlayerModeLocalPlayer, for future debug UI. |

Command-line names are case-insensitive. The initial command-line value overrides
the configured default; a later console/Blueprint change overrides that initial
choice. Console changes are not saved globally and do not leak to another PIE
window. A process launch parameter applies to all windows in that process.

Changing the override does not replace the current pawn. Reconnect or use
non-seamless map travel to apply it. Respawns and seamless travel retain the
mode accepted at login, including transfer to a replacement AVRController.
Forced VR is allowed without hardware for debugging, but supplies no fake poses.

UPlayerModeLocalPlayer::GetGameLoginOptions emits only a concrete
`PlayerMode=VR` or `PlayerMode=Flat`. UE uses it for local SpawnPlayActor, remote
login and split joins. This includes Steam's existing ClientTravel flow without
changes to the Steam plugin. Each connection reports its own choice; the server
never probes its own XR state to classify another player.

AVRGameMode::InitNewPlayer stores the validated mode on AVRController before
Super's player-start selection. GetDefaultPawnClassForController then selects
VRPawnClass or FlatPawnClass, defaulting to the configured BP_VRPlayer and
BP_FlatScreenPlayer assets. The native classes alone do not contain all authored
mesh/input/physics defaults. Missing, invalid and unresolved Auto login values
fall back to Flat; arbitrary client-supplied class paths are never loaded. If a
server-configured pawn asset is unavailable, an error is logged and the existing
DefaultPawnClass is used. The accepted mode replicates to the owning controller.

The default spawn/possess path creates the selected pawn directly. Placed
auto-possessed pawns or Blueprint overrides that bypass this path remain outside
the selection mechanism. Changing stereo after login does not switch pawn class.

## Validation scope

Focused tests: VRShooter.Player.FlatScreen.Runtime and
VRShooter.Player.FlatScreen.MixedPIE. The latter checks default desktop spawning,
shared mapping context, standard desktop movement/yaw replication and production
VR pose reception by a desktop listen-host observer, using injected tracking.
VRShooter.Player.Mode.Selection exercises production Auto resolution with supplied
XR/stereo state and primary/secondary PIE worlds, launch/console overrides,
login-option generation and controller mode transfer. Mode.FlatHostPIE,
Mode.VRHostPIE and Mode.DedicatedPIE exercise actual pre-spawn login selection,
owning-client mode replication and respawn retention with both configured
Blueprints. Mode.LegacyPIE covers missing/invalid login options falling back to Flat.
UE 5.7.4 Editor Win64 Development build and all five Mode tests passed under
NullRHI/no HMD. The network tests retain asset/socket/transient-network fixture
warnings and the legacy test's intentional invalid-option warning. Actual
seamless map travel was not run; controller mode transfer was checked directly.
Headset/compositor behavior, rendered appearance, physical mouse feel, Steam
transport, separate machines and packaged builds require separate checks.
