# Desktop observer and player selection

Updated 2026-12-15.

## VR hand poses

`BP_VRPlayer` owns one Palm Animator per hand. Each has a Manny hand preview,
a free pose slot, channels and a Grab fallback for the free thumb. The existing
`ABP_Locomotion` uses two independent linked instances of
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

The old XR sequences remain on disk. Their assignments were cleared from
both free hands and item previews. The channel bindings, masks and modes
remain configured. Until a base is assigned, a free hand passes the incoming
body animation through. Controller input affects fingers only after the
corresponding animations have been assigned.

### Fit a new grip

1. Select the **Interaction Point Socket** component in the item Blueprint.
   Set **Hand** and choose `SKM_MannyHand_Left` or `SKM_MannyHand_Right`
   for that side. Position the component under the intended interaction
   point. The mesh stores its own wrist offset. Keep the socket pivot at
   the grip and use a separate socket for each side.
2. Assign a non-additive Anim Sequence on `SK_Mannequin` as **Base Pose**,
   or choose **Edit Hand Pose** and start from **Base**. The first frame supplies
   the grip. Leaving the socket base empty preserves the free-hand result.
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
5. In **Edit Hand Pose**, choose **Base**, **Touch Pose** or **Channel**. In
   **Edit**, step through the selected joints, rotate with the viewport widget
   or the numeric fields and press **Set Key** before changing frames. New clips start with
   one frame interval. Set the interval count before the first key for a longer
   motion. Scrubbing only reads the clip. **Undo key** removes the latest key.
   **Discard** reloads the bound animation. Closing drops unsaved edits.
6. Use **Preview** to combine pressure sliders and touch checkboxes. **Reset
   preview** clears them. **Save As** creates a clip and changes only the chosen
   property. Save the item Blueprint to persist that binding. **Update original**
   affects every user of the animation. Reopen after structural changes to the
   Blueprint. Compiling reloads the selection from the Blueprint.

The two handle sockets on `BP_SemiAutoRevoler` retain their index channels.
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
and landing curve with BP_VRPlayer. The desktop pawn uses ABP_LocomotionReworked
and the VR pawn uses ABP_Locomotion.

Select **Legs IK** in either player Blueprint to tune that pawn independently.
**Limits** controls maximum foot height difference and leg reach. **Support**
controls the stationary speed and surface and sole tolerances. **Footprint**
controls the box and sweep distances. **Interpolation** sets foot and pelvis
speeds. **Pose** sets the pelvis offset. The two Blueprints inherit the
`LegsIKComponent` defaults in `Config/DefaultGame.ini` until overridden.
The legacy `BodyIKHelper` has its own settings. The visual height limit does
not change the movement component's step height.

With two valid boxes in motion, the signed `FootSupportBalance` curve mixes
both world heights throughout swing. Only the heavier planted leg constrains
the pelvis. Its reach correction fades to zero at equal shares using smoothstep
on the absolute balance. Local VR applies the same weight to additional pelvis
travel for eye alignment. Both legs retain the final reach limit. At rest the
lower box sets the height and both planted legs constrain the pose when feasible.

While moving on two valid boxes, the lighter planted foot can start lifting
before swing if its box is lower and the solved hip already puts it out of
reach. Each frame tests the ankle at the box with the current leg limit.
The same smoothstep weight closes the gap from that limited sole to smoothed
body support in world Z. A higher interpolated sole stays higher. A reachable
box never triggers lift through interpolation lag alone. Swing immediately
preserves the full animated minimum before the final reach limit. When reach
returns, load reverses or movement stops, interpolation continues from the
last limited height. This correction leaves the pelvis and eye targets intact.

For local VR, the Body rig aligns `VRViewPoint` and the camera to
`ViewSupportZ + min(TrackedEyeHeight, StandingEyeHeight)` in world units.
The accepted standing calibration limits height above the smoothed support.
On a continuous ramp the support follows the plane under the character center.
On steps it follows the boxes and weight transfer in both directions. The camera
moves the shared tracking origin once before physics. Repeated camera reads
preserve this height. A missing solve or invalidated sample falls back to the
published socket. Capsule collision still limits movement and expansion.
The head and camera can intersect low overhead geometry until the separate
[clearance work](../../../PROJECT_CONTEXT.md#validation-and-open-work) is complete.

In either locomotion AnimBP, open **Class Defaults → Play Rate Settings**.
`C_WalkingStrideBySpeed` and `C_RunningStrideBySpeed` supply the base stride.
`/Game/PlayerAnimation/Curves/C_StrideScaleBySlope` then multiplies it by
1.00 at 0°, 0.95 at 15°, 0.80 at 30° and 0.70 from 45° onward. The angle
follows actual horizontal travel over the face under the mesh pivot. Uphill
and downhill share the same response. Contour travel targets 1.
**Slope Half Life** smooths only this factor in seconds (0.06 by default,
zero for immediate response). Stop, fall, teleport or loss of the walkable
surface resets it. Standing and Crouch share the final stride and playback
rate. The pose offset uses the same stride. Gameplay speed stays unchanged.

The existing GM_VR retains BP_FlatScreenPlayer as its Default Pawn Class fallback
and selects a configured VR/Flat Blueprint per connection. It retains
BP_VRController, which still installs IMC_VR for local players.
The desktop pawn uses IA_Walk and IA_Jump in IMC_VR. The WASD sprint input uses
IA_KeyboardWalk and IA_KeyboardSprint in the same context. Press Left Shift
while moving forward or sideways to sprint. The sprint persists after release
until desired speed falls below the walking limit or the input enters the rear
sector. Both pawn types use the limits in Project Settings > Game > Locomotion.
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
