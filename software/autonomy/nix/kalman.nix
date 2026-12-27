# mherb/kalman (MIT): extended and unscented Kalman filters on Eigen, header-only. Not in
# nixpkgs, and it has no tagged release: pinned to its last commit.
{ stdenvNoCC, fetchFromGitHub }:

stdenvNoCC.mkDerivation {
  pname = "kalman";
  version = "0-unstable-2018-08-22";

  src = fetchFromGitHub {
    owner = "mherb";
    repo = "kalman";
    rev = "9f40c2f7bedb08e964297a00a2b9360036590896";
    hash = "sha256-eQ/Yt/edcXFC1MwB/H4DDu+40AGOHd88j1O8+nAwEvs=";
  };

  dontBuild = true;
  installPhase = ''
    mkdir -p $out/include
    cp -R include/kalman $out/include/
  '';
}
