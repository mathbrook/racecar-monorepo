# zenoh-cpp 1.10.1, copied from nixpkgs (this flake's pin has 1.4.0, whose zenoh-cpp has a broken
# CMake config). Drop it when the pin moves past 1.10.
{
  lib,
  stdenv,
  fetchFromGitHub,
  cmake,
  zenoh-c,
}:

stdenv.mkDerivation (finalAttrs: {
  pname = "zenoh-cpp";
  version = "1.10.1"; # nixpkgs-update: no auto update

  src = fetchFromGitHub {
    owner = "eclipse-zenoh";
    repo = "zenoh-cpp";
    tag = finalAttrs.version;
    hash = "sha256-DSAqzca+KpbAyrqxQS3qflAFpHJgPCdu8tKffqk4DWY=";
  };

  cmakeFlags = [
    (lib.cmakeBool "ZENOHCXX_ZENOHC" true)
    (lib.cmakeBool "ZENOHCXX_ZENOHPICO" false)
  ];

  nativeBuildInputs = [
    cmake
  ];

  propagatedBuildInputs = [
    zenoh-c
  ];

  strictDeps = true;
  __structuredAttrs = true;

  meta = {
    description = "C++ API for zenoh";
    homepage = "https://github.com/eclipse-zenoh/zenoh-cpp";
    license = with lib.licenses; [
      asl20
      epl20
    ];
    maintainers = with lib.maintainers; [ markuskowa ];
  };
})
