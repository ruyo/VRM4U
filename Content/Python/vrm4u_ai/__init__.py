import unreal

from .compatibility import is_supported


if is_supported():
    from . import skills
    from . import tests
    from . import toolsets

    toolsets._registration.register()

    if hasattr(unreal, "PythonTestBridge"):
        # Import the bridge before registration even if PythonScriptPlugin starts after VRM4U.
        from _unittest_runner.unittest_runner_bridge import register_test_runner

        register_test_runner(tests.__name__, "AI.Toolsets.VRM4U")
    else:
        tests._test_runner = unreal.PythonTestRunner.create(
            "AI.Toolsets.VRM4U",
            unreal.PythonTestRunnerSearchOptions(root_module=tests.__name__),
        )
