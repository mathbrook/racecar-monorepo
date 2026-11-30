# The Python API (python/ksu_can), checked against every car's vectors and the runtime's
# cases (python/tests). A car's data is a codec output's folder: ksu_can.load(codec/<car>).
{ lib, python3Packages, codec }:

python3Packages.buildPythonPackage {
  pname = "ksu-can";
  version = "0";
  pyproject = true;
  src = lib.fileset.toSource {
    root = ../python;
    fileset = ../python;
  };
  build-system = [ python3Packages.setuptools ];
  dependencies = [ python3Packages.cantools ];
  optional-dependencies.bus = [ python3Packages.python-can ];
  nativeCheckInputs = [ python3Packages.pytestCheckHook ];
  preCheck = "export KSU_CAN_CODEC=${codec}";
  pythonImportsCheck = [ "ksu_can" ];
}
