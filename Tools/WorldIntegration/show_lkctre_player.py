"""Frame the selected LKCTRE patch with the current PIE preview pawn."""
import unreal as u

world = u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world()
if world is None:
    raise RuntimeError("Start Play in the FlyingStartup viewport first.")

regions = [
    actor for actor in u.GameplayStatics.get_all_actors_of_class(world, u.FlyingRegionalWorld)
    if actor.get_loaded_mesh_count() > 0
]
if len(regions) != 1:
    raise RuntimeError(f"Expected one loaded LKCTRE region, found {len(regions)}.")

controller = u.GameplayStatics.get_player_controller(world, 0)
pawn = controller.get_controlled_pawn() if controller else None
if not isinstance(pawn, u.DefaultPawn):
    raise RuntimeError(f"Expected the editor preview pawn, found {pawn}.")

region = regions[0]
center, extent = region.get_actor_bounds(False)
forward = region.get_actor_forward_vector()
up = region.get_actor_up_vector()
position = center - forward * 29000.0 + up * (extent.z + 18500.0)
rotation = u.MathLibrary.find_look_at_rotation(position, center)
pawn.set_actor_location(position, False, True)
location = pawn.get_actor_location()
if any(abs(getattr(location, axis) - getattr(position, axis)) > 10 for axis in ("x", "y", "z")):
    raise RuntimeError("Could not place the preview pawn above LKCTRE.")
controller.set_control_rotation(rotation)
controller.set_view_target_with_blend(pawn, 0.0)
u.log(f"LKCTRE_PLAYER_PREVIEW {pawn.get_name()} location={position} rotation={rotation}")
