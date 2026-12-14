# Desktop observer and player selection

Updated 2026-12-14.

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

A collision-testing SpringArm holds the camera 300 cm behind an anchor 60 cm
above the capsule center. Control rotation drives the camera; capsule yaw follows
the controller, while capsule pitch/roll stay upright. Standard ACharacter/CMC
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
