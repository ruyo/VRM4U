import unreal

import toolset_registry


def _import_vrm_file_with_editor_defaults(
    source_file: str,
    destination_package_path: str,
    material_type: unreal.VRMImportMaterialType,
) -> unreal.VrmAssetListObject:
    return (
        unreal.VrmImporterBPFunctionLibrary
        .import_vrm_file_with_editor_defaults(
            source_file,
            destination_package_path,
            material_type,
        )
    )


@unreal.uclass()
class VRM4UAssetToolset(unreal.ToolsetDefinition):
    """Imports VRM, VRMA, and other VRM4U-supported model or animation files,
    retargets animation sequences with an IK Retargeter, and identifies
    assets that need VRM4U-aware adjustment. VRM4U plugin
    settings can also enable PMX/MMD models and all Assimp-supported formats.
    Consult the registered VRM4U workflow guidance before modifying generated
    assets."""

    @toolset_registry.tool_call
    @staticmethod
    def import_vrm_model(
        source_file: str,
        destination_package_path: str,
        material_type: unreal.VRMImportMaterialType,
    ) -> unreal.VrmAssetListObject:
        """Imports a VRM4U-supported model or animation file with an explicit
        material type and the import dialog's defaults for the source format.

        VRM, VRMA, GLB, and BVH are supported by default. Additional extensions
        and all Assimp-supported formats, including PMX/MMD models, can be
        enabled in the VRM4U plugin settings. The import dialog is not
        displayed, and generated assets remain unsaved after the operation.

        Args:
            source_file: VRM4U-supported model or animation file on disk.
            destination_package_path: Long package name that will contain the
                generated assets, such as /Game/Characters/Alicia.
            material_type: Material implementation used for generated
                materials.

        Returns:
            The generated VRM asset list.
        """
        if not source_file:
            raise ValueError("Source file must not be empty.")
        if not destination_package_path:
            raise ValueError(
                "Destination package path must not be empty."
            )

        imported_asset = _import_vrm_file_with_editor_defaults(
            source_file,
            destination_package_path,
            material_type,
        )
        if imported_asset is None:
            raise RuntimeError(
                "VRM4U failed to import the model. Check the source file, "
                "destination package path, and Output Log."
            )

        return imported_asset

    @toolset_registry.tool_call
    @staticmethod
    def retarget_animations(
        animations: list[unreal.AnimSequence],
        ik_retargeter: unreal.IKRetargeter,
        target_mesh: unreal.SkeletalMesh,
        destination_path: str | None = None,
        source_mesh: unreal.SkeletalMesh | None = None,
    ) -> list[unreal.AnimSequence]:
        """Bakes animation sequences onto a target mesh using an IK Retargeter.

        Args:
            animations: Source sequences compatible with the source mesh.
            ik_retargeter: Retargeter configured for the source-to-target direction.
            target_mesh: Mesh whose proportions and skeleton the output will use.
            destination_path: Existing Content Browser folder such as /Game/Motions.
                An empty path uses the target mesh's folder.
            source_mesh: Mesh used to evaluate the input poses. Defaults to the
                retargeter's source preview mesh.

        Returns:
            New, unsaved sequences, one per distinct input. Names include the
            target mesh name and receive a numeric suffix on collision.
        """
        if not animations or any(animation is None for animation in animations):
            raise ValueError("Supply at least one sequence and no null entries.")
        if ik_retargeter is None or target_mesh is None:
            raise ValueError("Supply an IK Retargeter and a target skeletal mesh.")
        if source_mesh is None:
            controller = unreal.IKRetargeterController.get_controller(ik_retargeter)
            source_mesh = controller.get_preview_mesh(unreal.RetargetSourceOrTarget.SOURCE)
        if source_mesh is None:
            raise ValueError("Supply source_mesh or set the retargeter's source preview mesh.")
        source_skeleton = source_mesh.get_editor_property("skeleton")
        target_skeleton = target_mesh.get_editor_property("skeleton")
        if source_skeleton is None or target_skeleton is None:
            raise ValueError("Both meshes must have a skeleton.")

        asset_data = unreal.AssetRegistryHelpers.create_asset_data
        folder = (destination_path or str(asset_data(target_mesh).package_path)).rstrip("/")
        editor_assets = unreal.get_editor_subsystem(unreal.EditorAssetSubsystem)
        if (
            not folder.startswith("/")
            or "." in folder or "\\" in folder or "//" in folder
            or not editor_assets.does_directory_exist(folder)
        ):
            raise ValueError(f"Expected an existing Content Browser folder, got '{folder}'.")

        sources = list(dict.fromkeys(animations))
        source_assets = []
        for animation in sources:
            data = asset_data(animation)
            if not data.is_valid():
                raise ValueError(f"Expected a sequence asset, got {animation.get_path_name()}.")
            skeleton = animation.get_skeleton()
            if skeleton is None or (
                skeleton != source_skeleton
                and skeleton not in source_skeleton.compatible_skeletons
                and source_skeleton not in skeleton.compatible_skeletons
            ):
                raise ValueError(
                    f"{animation.get_path_name()} is incompatible with "
                    f"source mesh {source_mesh.get_path_name()}."
                )
            source_assets.append(data)

        inputs = unreal.IKRetargetBatchOperationInputs(
            assets_to_retarget=source_assets,
            ik_retarget_asset=ik_retargeter,
            source_mesh=source_mesh,
            target_mesh=target_mesh,
            target_path=folder,
            suffix=f"_{target_mesh.get_name()}",
            use_source_path=False,
            include_referenced_assets=False,
            overwrite_existing_files=False,
        )
        results = unreal.IKRetargetBatchOperation.run_batch_retarget(inputs)
        sequences = [result.get_asset() for result in results]
        # The engine can return duplicates even if its retarget processor failed
        # to initialize after clearing their bone tracks.
        if len(sequences) != len(sources) or any(
            str(result.package_path).casefold() != folder.casefold()
            or not isinstance(sequence, unreal.AnimSequence)
            or sequence in sources
            or sequence.get_skeleton() != target_skeleton
            or not unreal.AnimationLibrary.get_animation_track_names(sequence)
            for result, sequence in zip(results, sequences)
        ):
            paths = ", ".join(str(result.package_name) for result in results)
            raise RuntimeError(
                f"Retargeting did not produce all requested sequences. Check the "
                f"IK Retargeter and Output Log. Returned packages: {paths or '(none)'}."
            )
        return sequences

    @toolset_registry.tool_call
    @staticmethod
    def is_vrm4u_adjustment_target(asset: unreal.Object) -> bool:
        """Returns whether the specified asset is a VRM4U adjustment target.

        Args:
            asset: The asset to inspect.

        Returns:
            True when the asset belongs to a VRM4U import, is a VRM4U-derived
            material, or is a skeletal mesh using such a material.
        """
        if asset is None:
            raise ValueError("Asset must not be null.")

        if VRM4UAssetToolset._is_direct_vrm4u_asset(asset):
            return True

        if isinstance(asset, unreal.MaterialInterface):
            return VRM4UAssetToolset._is_vrm4u_material(asset)

        if isinstance(asset, unreal.SkeletalMesh):
            return any(
                VRM4UAssetToolset._is_vrm4u_material(
                    slot.material_interface
                )
                for slot in asset.materials
                if slot.material_interface is not None
            )

        return False

    @staticmethod
    def _is_direct_vrm4u_asset(asset: unreal.Object) -> bool:
        vrm4u_types = (
            unreal.VrmAssetListObject,
            unreal.VrmMetaObject,
            unreal.VrmLicenseObject,
            unreal.Vrm1LicenseObject,
        )
        if isinstance(asset, vrm4u_types):
            return True

        asset_list = (
            unreal.VrmBPFunctionLibrary
            .vrm_get_vrm_asset_list_object_from_asset(asset)
        )
        return asset_list is not None

    @staticmethod
    def _is_vrm4u_material(material: unreal.MaterialInterface) -> bool:
        visited = set()
        current = material

        while current is not None:
            object_path = current.get_path_name()
            if object_path in visited:
                return False
            visited.add(object_path)

            if object_path.startswith("/VRM4U/"):
                return True
            if VRM4UAssetToolset._is_direct_vrm4u_asset(current):
                return True
            if not isinstance(current, unreal.MaterialInstance):
                return False

            current = current.parent

        return False
