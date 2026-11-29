# Python packages the VM tests need that nixpkgs doesn't ship.
{ fetchgit }:
pyfinal: pyprev:
let
  mcapSrc = fetchgit {
    url = "https://github.com/foxglove/mcap.git";
    rev = "675d0e4fd2c64ddd58aa9791854092ae9cb79750";
    sha256 = "sha256-mW3TCYcfTTEVWIFVcvrfBukjKCYZuz7bJy1XBAzbUyI=";
  };
in
{
  mcap = pyfinal.buildPythonPackage {
    pname = "mcap";
    version = "0-unstable";
    pyproject = true;
    build-system = [ pyfinal.setuptools pyfinal.wheel ];
    doCheck = false;
    src = mcapSrc + "/python/mcap";
    dependencies = [ pyfinal.lz4 pyfinal.zstandard ];
    pythonImportsCheck = [ "mcap" ];
  };
}
