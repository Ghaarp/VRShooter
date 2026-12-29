# Interaction UI

Native UI uses four inventory-slot Leashes and per-point Price Tags.

## Integration

`AVRPlayer` creates `LeftInteractionUI` and `RightInteractionUI` as native `UInteractionUIComponent` instances inherited by existing player Blueprints. Their reflected properties retain the `UInteractionUIComponent` base type and the original subobject names, preserving existing settings and Blueprint references. BeginPlay initializes each with its hand slot and player camera. No Blueprint graph changes are required.

Both retain `bFollowHandSelection` and consume the hand selection cache only for item Price Tags. They never draw item or inventory fallback lines in automatic mode. Offscreen items and points without highlights produce no item Leash.

`AVRPlayer` also creates four `UInventoryInteractionUIComponent` instances: LeftSpineInteractionUI, RightSpineInteractionUI, LeftBeltInteractionUI and RightBeltInteractionUI. BeginPlay binds each to its matching native InventorySlot and the camera. Each slot owns one Leash shared by both hands; the component tests current hand eligibility rather than following only the nearest cached selection. Multiple nearby eligible slots can show simultaneously.

Eligibility uses `UHandSlot::CanUseInventorySlot`: existing owner, range, item compatibility and extraction rules plus a confirmed local grip for deposit and no other grips/reservations on the held item. A free hand cannot activate an empty slot. Pending grabs/stores, inactive hands, out-of-range targets and nonlocal views do not show a Leash. UI checks issue no gameplay requests and do not change selection; Grab/Release still use the normal selected slot.

Stored items expose their owner's occupied inventory slot to a free hand. The callout uses the stored actor's explicitly marked MainPoint for its text. Grab extracts that MainPoint with instant attachment. Missing, inactive, zero-range or hand-incompatible MainPoints disable extraction. Other players cannot select the slot, and direct point reservations on stored items are rejected for all players. Server extraction validates hand/source revisions, the stored attachment ID and current MainPoint before releasing inventory. As with other Grab requests, server admission does not validate distance.

Configure localized `InteractionDisplayName` on the interactable actor (default **Item**), optionally override it on an interaction point, and configure individual inventory slots (default **Inventory**). The `IInteractablePoint::GetInteractionDisplayName()` contract supplies these names. Values are authored locally, not replicated; dynamic names need their own existing gameplay synchronization. Automatic mode refreshes text each tick, including for an unchanged target. Custom unnamed points retain the diagnostic runtime object-name fallback; `ResolveTargetText` remains overridable in Blueprint.

Standalone/custom UI components default to manual mode:

```cpp
InteractionUI->Initialize(HandSlot, Camera);
InteractionUI->SetTarget(Result.Point, ItemDisplayName);
```

Initialize installs tick prerequisites. Manual SetTarget keeps its weak target until replaced or cleared; SetTargetObject is available in Blueprint. In automatic mode the hand cache replaces manual submissions on the next tick. Manual standalone components retain individual appearance settings. Native inventory Leashes read one shared configuration from the VRPlayer.

## Per-point highlights

Attach a `UInteractionPointWidgetComponent` directly beneath each interaction point that should have a Price Tag. Inventory/Outer points can omit it. Each component creates its own `UUI_ItemHighlightBase` instance; animation, opacity and timeout state belong to that point. BP_Cube uses the authored `/Game/UI/UW_ItemHighlight`; BP_TwoHandStick currently has highlights on GripLower and GripUpper only.

For the selected target, `UInteractionUIComponent` checks the item's mesh bounds against the camera frustum before updating visuals. Non-colliding meshes count; widget bounds do not. XR uses the stereo device's per-eye projections and view offsets: intersection with either eye is sufficient. Desktop uses the camera FOV and viewport aspect ratio. A 2 cm exit margin reduces switching at the boundary. This is a game-thread geometric check, with no obstacle traces, occlusion queries or render-time late-update guarantee.

- In view: request that point's highlight, face it toward the local camera, and hide the player's line UI.
- Outside view: release the highlight; automatic hand UI does not draw an item Leash.
- Storage inventory targets use their dedicated slot Leashes. A stored item's target is its InventorySlot.
- A selected recharge slot uses the existing Leash of the free hand, with the hand's fixed left or right anchor. The line reaches the selected socket and the label shows `Type (current_count/max_count)` for the other hand's firearm.
- Standalone components in manual mode retain the original line API for compatibility. All connectors use the actual target world position, including behind the camera; only their joints and labels occupy the camera-relative UI plane.

Highlight requests are tracked per UI source. Releasing one hand does not hide a point still selected by another. Clearing/replacing a target, deactivation, reinitialization and teardown release that source; destroyed sources are pruned. Released highlights animate out normally; item fallback lines do not appear.

The highlight reads `UInteractionPoint::GetInteractionDisplayName()` on refresh, preserving localized `FText`, point overrides and actor-name fallback. The old `UpdateItemName(FName)` entry point remains available. `ItemName` and `ShowAnimation` bindings are optional: authored designer widgets can supply them; the default supplies a compact native text panel and an opacity fade at `AnimSpeedMultiplier`. Show/hide can reverse an authored animation during transitions. Component offset, scale, draw size and widget class are editable per point in the actor Blueprint. Presentation is local and does not change selection or replication.

## Inventory reach and storage

Select an inventory slot in `BP_VRPlayer` to configure its two body sockets.

- **Socket Name** sets the storage pose. The item's Outer aligns with `GetPointTransform()` on deposit.
- **Interaction Socket Name** sets the centre for both hands and the start of the Leash. `GetPointLocation()` follows the socket on the current full-body mesh. An empty name or unavailable socket or mesh falls back to the slot component's position.

| Slot | Socket Name | Interaction Socket Name |
| --- | --- | --- |
| LeftSpineSlot | SlotSpineLeft | SlotShoulderLeft |
| RightSpineSlot | SlotSpineRight | SlotShoulderRight |
| LeftBeltSlot | SlotPelvisLeft | None |
| RightBeltSlot | SlotPelvisRight | None |

Adjust the two shoulder sockets on `SK_Mannequin` under `spine_05`. In the first frame of `AS_Neutral_Pose` at unit scale, each starts 8 cm above its shoulder joint. Moving these sockets leaves stored equipment in place. All four slots use a 16 cm Interaction Range. A hand must be strictly inside the radius to select a slot by proximity. When zones overlap, the nearest eligible interaction centre wins.

## Four inventory Leashes

Each slot has a fixed diagonal point on a camera-relative circle:

| | Left | Right |
| --- | --- | --- |
| Upper | LeftSpineSlot | RightSpineSlot |
| Lower | LeftBeltSlot | RightBeltSlot |

`SlotAnchor` fixes the quadrant independently of which hand is eligible. Edit **VRPlayer / VRSettings / Inventory Leashes / Inventory Leash Settings** once for all four components. The Blueprint-writable `FInventoryLeashSettings` contains plane distance, circle radius/percentage, safe angles, label width/height/font/padding/gap, line thickness/percentage/color, label resolution, overlay material and sort priority.

`SlotAnchorRadius` is 25 physical centimeters by default and is multiplied by `AnchorRadiusPercent`. The diagonal offsets are radius / sqrt(2). Safe fitting reduces one common radius rather than producing an ellipse, reserving maximum label dimensions so item-name changes do not move anchors. Components synchronize from their owning VRPlayer each update, including runtime Blueprint changes. Font/material changes rebuild cached Slate/material visuals. Duplicate component categories are hidden; old reflected fields remain for compatibility and non-VR standalone use. The two hand Price Tag sources and authored item widgets are unaffected.

The connector starts at the interaction centre. Labels and underlines extend outward on their slot's side. A stored slot displays the stored MainPoint's name. An empty compatible destination uses the slot's display name. Both hands share one presentation per slot.

The old arc implementation remains removed, with its saved class references redirected to the original base component. The original two-anchor layout serves manual base-component callers and selected recharge slots.

## Layout and rendering

- Inventory anchor indices are 0 = left spine, 1 = right spine, 2 = left belt, 3 = right belt. Hand Leashes and the manual layout use the two horizontal hand anchors.
- `AnchorRadiusPercent` scales SlotAnchorRadius for inventory UI and AnchorRadii.X for manual legacy UI. The safe cone caps the effective radius. Legacy AnchorCount, AnchorDirections and AnchorSwitchThreshold remain for serialized/Blueprint compatibility but are ignored.
- `LineThicknessPercent` scales both line diameters together: 100 preserves the original `LineThickness` (default 0.15 cm), 200 doubles it. Base centimeter values remain available under advanced settings; the percentage controls are editable and Blueprint-writable.
- Slate measures shaped text and font-space padding. LabelPaddingSpaces defaults to one per end; underline length matches the padded footprint. LabelHeight sets physical height, LabelWidth caps padded width, and LabelResolution controls render-target resolution. Long labels shrink proportionally.
- Dimensions use physical centimeters via WorldToMeters, independent of actor scale. Inventory layout uses fixed slot diagonals; manual legacy UI uses fixed hand anchors. Both share safe fitting and horizontal label placement. Legacy generic anchor/projection helpers remain available but do not select runtime anchors.
- Two reusable cylinders and a world-space WidgetComponent render only for the owning player, without collision, shadows, navigation, replication, or capture visibility. Every cylinder material slot, including caps, receives the same white-texture/tint material; no section retains the default mesh material. Solid lines use the tint for BackColor too, rather than transparent black; text keeps its separate widget material.
- Translucent/unlit rendering disables depth testing and uses After Motion Blur with high sort priority. Scene geometry cannot occlude it; compositor or later overlays still can.
- All pieces share the game-thread camera pose, outside HMD late-update hierarchy. Strict render-thread head locking remains unimplemented.
- Invalid targets, remote players and deactivation hide the callout. Eligible inventory slots retain Leashes outside view, with labels inside the safe cone.

## Material requirements

Editor builds create a shared transient copy of `/Engine/EngineMaterials/Widget3DPassThrough_Translucent`, enable depth bypass/After Motion Blur, and compile it. No asset is saved; first use may compile shaders.

Cooked builds require an assigned, precompiled OverlayMaterial: two-sided, unlit, translucent, Disable Depth Test, After Motion Blur, and Widget3DPassThrough-compatible. Preserve SlateUI, TintColorAndOpacity, BackColor, and OpacityFromTexture parameters. Text and solid lines share this parent. Without it, the cooked component logs an error and hides the callout.

`BP_VRPlayer` assigns `/Game/UI/M_HandLeashOverlay` to both hand UI components for recharge-slot callouts.

## Validation and remaining work

The UI tests cover hand selection, highlight ownership and widget parenting,
inventory transfers, and layout for all four slot Leashes. They also check that
shared settings on the player Blueprint reach each slot and that connectors
start at the actual target position.

Cooked builds require the overlay material described above. Font legibility,
line aliasing, safe field of view and stability during fast head motion still
need a headset check.
