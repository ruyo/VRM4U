from unittest import mock

import unreal

from toolset_registry.tests.toolset_testcase import ToolCallTestCase
from vrm4u_ai.toolsets import vrm4u_asset
from vrm4u_ai.toolsets.vrm4u_asset import VRM4UAssetToolset


class VRM4UAssetToolsetTestCase(ToolCallTestCase):
    """Tests VRM4U asset import, animation retargeting, and identification."""

    def test_import_vrm_model_forwards_material_type(self):
        expected_asset = unreal.new_object(unreal.VrmAssetListObject)
        material_type = unreal.ImportOptionData().material_type

        with mock.patch.object(
            vrm4u_asset,
            "_import_vrm_file_with_editor_defaults",
            return_value=expected_asset,
        ) as import_model:
            result = VRM4UAssetToolset.import_vrm_model(
                "C:/Models/Alicia.vrm",
                "/Game/Characters/Alicia",
                material_type,
            )

        self.assertIs(result, expected_asset)
        import_model.assert_called_once_with(
            "C:/Models/Alicia.vrm", "/Game/Characters/Alicia", material_type
        )

    def test_import_vrm_model_raises_on_empty_source(self):
        material_type = unreal.ImportOptionData().material_type
        with self.assertToolRaisesRuntimeError() as error:
            VRM4UAssetToolset.import_vrm_model(
                "",
                "/Game/Characters/Alicia",
                material_type,
            )
        self.assertIn("Source file must not be empty", str(error.exception))

    def test_import_vrm_model_raises_on_empty_destination(self):
        material_type = unreal.ImportOptionData().material_type
        with self.assertToolRaisesRuntimeError() as error:
            VRM4UAssetToolset.import_vrm_model(
                "C:/Models/Alicia.vrm",
                "",
                material_type,
            )
        self.assertIn(
            "Destination package path must not be empty",
            str(error.exception),
        )

    def test_import_vrm_model_raises_when_import_fails(self):
        material_type = unreal.ImportOptionData().material_type
        with mock.patch.object(
            vrm4u_asset,
            "_import_vrm_file_with_editor_defaults",
            return_value=None,
        ):
            with self.assertToolRaisesRuntimeError() as error:
                VRM4UAssetToolset.import_vrm_model(
                    "C:/Models/Alicia.vrm",
                    "/Game/Characters/Alicia",
                    material_type,
                )
        self.assertIn(
            "VRM4U failed to import the model",
            str(error.exception),
        )

    def test_vrm_asset_list_is_identified(self):
        asset = unreal.new_object(unreal.VrmAssetListObject)
        self.assertTrue(
            VRM4UAssetToolset.is_vrm4u_adjustment_target(asset)
        )

    def test_unrelated_asset_is_not_identified(self):
        asset = unreal.new_object(unreal.Texture2D)
        self.assertFalse(
            VRM4UAssetToolset.is_vrm4u_adjustment_target(asset)
        )

    def test_mesh_using_vrm4u_derived_material_is_identified(self):
        parent = unreal.load_asset(
            "/VRM4U/MaterialUtil/UE5/Material/M_VrmMToonBaseOpaque"
        )
        self.assertIsNotNone(parent)

        material = unreal.new_object(unreal.MaterialInstanceConstant)
        material.set_editor_property("parent", parent)

        mesh = unreal.new_object(unreal.SkeletalMesh)
        mesh.set_editor_property(
            "materials",
            [unreal.SkeletalMaterial(material_interface=material)],
        )

        self.assertTrue(
            VRM4UAssetToolset.is_vrm4u_adjustment_target(mesh)
        )

    def test_null_asset_raises(self):
        with self.assertToolRaisesRuntimeError() as error:
            VRM4UAssetToolset.is_vrm4u_adjustment_target(None)
        self.assertIn("Asset must not be null", str(error.exception))


class RetargetAnimationsTestCase(ToolCallTestCase):
    def setUp(self):
        folder = "/VRM4U/Util/BaseCharacter/Mesh/"
        self.source = unreal.load_asset(folder + "A_VRoidSimple_Apose")
        self.target = unreal.load_asset(folder + "SK_VRoidSimple")
        self.retargeter = unreal.new_object(unreal.IKRetargeter)

    def retarget(self, **changes):
        arguments = dict(
            animations=[self.source],
            ik_retargeter=self.retargeter,
            target_mesh=self.target,
            source_mesh=self.target,
        )
        arguments.update(changes)
        return VRM4UAssetToolset.retarget_animations(**arguments)

    def test_uses_preview_and_builds_unsaved_batch(self):
        controller = unreal.IKRetargeterController.get_controller(self.retargeter)
        controller.set_preview_mesh(unreal.RetargetSourceOrTarget.SOURCE, self.target)
        expected = unreal.load_asset("/VRM4U/Util/BaseCharacter/Mesh/A_VRoidSimple_Tpose")
        data = unreal.AssetRegistryHelpers.create_asset_data(expected)
        with mock.patch.object(vrm4u_asset.unreal, "IKRetargetBatchOperation") as batch:
            batch.run_batch_retarget.return_value = [data]
            result = self.retarget(animations=[self.source, self.source], source_mesh=None)
        self.assertEqual(list(result), [expected])
        inputs, = batch.run_batch_retarget.call_args.args
        self.assertEqual([item.get_asset() for item in inputs.assets_to_retarget], [self.source])
        self.assertEqual(inputs.ik_retarget_asset, self.retargeter)
        self.assertEqual(inputs.source_mesh, self.target)
        self.assertEqual(inputs.target_mesh, self.target)
        self.assertEqual(inputs.target_path, str(data.package_path))
        self.assertEqual(inputs.suffix, "_SK_VRoidSimple")
        self.assertFalse(inputs.include_referenced_assets)
        self.assertFalse(inputs.overwrite_existing_files)

    def test_invalid_inputs_raise_before_batch(self):
        other_mesh = unreal.load_asset("/Engine/EditorMeshes/SkeletalMesh/DefaultSkeletalMesh")
        cases = [
            (dict(animations=[]), "at least one sequence"),
            (dict(animations=[None]), "null entries"),
            (dict(ik_retargeter=None), "IK Retargeter"),
            (dict(target_mesh=None), "target skeletal mesh"),
            (dict(source_mesh=None), "source preview mesh"),
            (dict(source_mesh=unreal.new_object(unreal.SkeletalMesh)), "have a skeleton"),
            (dict(destination_path=self.target.get_path_name()), "Content Browser folder"),
            (dict(source_mesh=other_mesh), "incompatible"),
            (dict(animations=[unreal.new_object(unreal.AnimSequence)]), "Expected a sequence asset"),
        ]
        with mock.patch.object(vrm4u_asset.unreal, "IKRetargetBatchOperation") as batch:
            for arguments, message in cases:
                with self.subTest(message=message), self.assertToolRaisesRuntimeError() as error:
                    self.retarget(**arguments)
                self.assertIn(message, str(error.exception))
            batch.run_batch_retarget.assert_not_called()

    def test_incomplete_or_unconverted_batch_raises(self):
        source_data = unreal.AssetRegistryHelpers.create_asset_data(self.source)
        with mock.patch.object(vrm4u_asset.unreal, "IKRetargetBatchOperation") as batch:
            for results in ([], [source_data]):
                batch.run_batch_retarget.return_value = results
                with self.assertToolRaisesRuntimeError() as error:
                    self.retarget()
                self.assertIn("did not produce all requested sequences", str(error.exception))
