{
  description = "Gazebo (gz Harmonic) for the sim's rendered sensors: the ZED 2i and the OS1";

  # nix-ros-overlay packages Gazebo as ROS jazzy's vendor packages. Its cache doesn't
  # always have them for the overlay's nixpkgs: the first build can take half an hour.
  nixConfig = {
    extra-substituters = [ "https://ros.cachix.org" ];
    extra-trusted-public-keys = [ "ros.cachix.org-1:dSyZxI8geDCJrwgvCOHDoAfOm5sV1wCPjBkKL+38Rvo=" ];
  };

  inputs.nix-ros-overlay.url = "github:lopsided98/nix-ros-overlay/develop";

  outputs = { nix-ros-overlay, ... }:
    let
      system = "x86_64-linux";
      # The overlay's own nixpkgs, so Gazebo, its mesa and its glibc all agree
      pkgs = import nix-ros-overlay.inputs.nixpkgs {
        inherit system;
        overlays = [ nix-ros-overlay.overlays.default ];
      };
      gz = pkgs.callPackage ./gz.nix { };
    in
    {
      packages.${system} = {
        default = gz;
        inherit gz;
        spike = pkgs.callPackage ./spike.nix { inherit gz; };
        # The OS1 rendered on a track's world, posed from the plant (big-sim --sensors rendered-lidar)
        os1 = pkgs.callPackage ./os1.nix { inherit gz; };
      };
    };
}
