# Everything a car computer does, whatever the board: users, the car network, CAN,
# the logger and the offload app. The hosts in ../hosts only add board support.
{ config, lib, pkgs, inputs, ... }:

let
  cfg = config.ksu.carComputer;

  # ksu-ms-dbc is the source of truth for the vehicles and the bus bitrate.
  vehiclesJson = builtins.fromJSON
    (builtins.readFile "${inputs.ksu-ms-dbc}/gen_tool/vehicles.json");
  vehicleNames = builtins.attrNames vehiclesJson.vehicles;
  defaultVehicle = lib.findFirst
    (name: vehiclesJson.vehicles.${name}.default or false)
    (builtins.head vehicleNames)
    vehicleNames;
  vehicle = vehiclesJson.vehicles.${cfg.vehicle};
  networks = vehiclesJson.networks // (vehicle.networks or { });
  buses = vehiclesJson.buses // (vehicle.buses or { });
in
{
  imports = [
    inputs.data_acq.nixosModules.default
    ./data_offload_app.nix
    ./vectornav.nix
  ];

  options.ksu.carComputer = {
    vehicle = lib.mkOption {
      type = lib.types.enum vehicleNames;
      default = defaultVehicle;
      description = "Car configuration from ksu-ms-dbc's vehicles.json; picks the DBC and the CAN bitrate.";
    };

    canBitrate = lib.mkOption {
      type = lib.types.int;
      default = buses.${networks.daq}.bitrate;
      defaultText = lib.literalMD "the bitrate of the bus carrying the `daq` network in vehicles.json";
    };

    address = lib.mkOption {
      type = lib.types.str;
      default = "192.168.1.8/24";
      description = "Static address on the car network. DHCP runs as well, for bench use on another LAN.";
    };

    gateway = lib.mkOption {
      type = lib.types.str;
      default = "192.168.1.1";
    };

    recordingsDir = lib.mkOption {
      type = lib.types.str;
      default = "/home/nixos/recordings";
    };

    raceday = lib.mkEnableOption ''
      the locked-down system for competition: SSH keys only, no passwords, and a firewall
      with only the logger, the offload app, SSH and mDNS open. Off, it is wide open for
      the bench: `nixos`/`nixos`, password SSH, no firewall. The `<host>-raceday`
      configurations, which `RACEDAY=1 deploy.sh` builds
    '';

    sshAuthorizedKeys = lib.mkOption {
      type = lib.types.listOf lib.types.str;
      default = [
        "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIN7Z5ILsaG1EqdaLHeELPagVTCqCNNUNHLHapRF+Hh/4"
      ];
      description = "SSH public keys allowed to log in as `nixos`: the only way in on raceday.";
    };

    control.enable = lib.mkEnableOption ''
      ksu_daq_control on the DAQ bus: a torque ceiling for the VCU's supervisor, which only
      ever commands less than the driver asks for
    '';
  };

  config = {
    boot.zfs.forceImportRoot = false;

    # NTP time sync flag (network time protocol)
    services.timesyncd.enable = false;

    nix.settings.experimental-features = [ "nix-command" "flakes" ];
    # deploy.sh copies store paths as nixos and activates them with sudo.
    nix.settings.trusted-users = [ "nixos" ];
    security.sudo.wheelNeedsPassword = false;

    # The bench system's password is the user name; raceday's has keys only
    users.mutableUsers = !cfg.raceday;
    users.users.nixos = {
      isNormalUser = true;
      password = lib.mkIf (!cfg.raceday) "nixos";
      group = "nixos";
      extraGroups = [ "wheel" "dialout" ];
      openssh.authorizedKeys.keys = cfg.sshAuthorizedKeys;
    };
    users.groups.nixos = { };

    services.openssh = {
      enable = true;
      openFirewall = true;
      settings = {
        PasswordAuthentication = !cfg.raceday;
        KbdInteractiveAuthentication = !cfg.raceday;
        PermitRootLogin = "no";
      };
    };
    # <hostname>.local
    services.avahi = {
      enable = true;
      nssmdns4 = true;
      openFirewall = true;
      publish = {
        enable = true;
        addresses = true;
      };
    };

    # Git setup
    programs.git = {
      enable = true;
      config = {
        user.name = "";
        user.email = "";
      };
    };

    # Utils and other apps you want
    environment.systemPackages = with pkgs; [
      can-utils
      iperf3
      usbutils
      htop
      vim
    ];

    # Network settings. networkd matches by link type, so no host needs its
    # interface names, and it brings CAN up whenever an adapter appears.
    # Wide open on the bench; on raceday only these, SSH and mDNS
    networking.firewall = {
      enable = cfg.raceday;
      allowedTCPPorts = [
        8765 # ksu_daq Foxglove WebSocket
        3000 # data_offload_app
      ];
    };
    networking.useDHCP = false;
    networking.useNetworkd = true;
    systemd.network = {
      enable = true;
      # Booting must not wait for a network the car may not have.
      wait-online.enable = false;
      networks."10-ethernet" = {
        matchConfig.Type = "ether";
        address = [ cfg.address ];
        gateway = [ cfg.gateway ];
        networkConfig.DHCP = "ipv4";
        linkConfig.RequiredForOnline = "no";
      };
      networks."20-can" = {
        matchConfig.Type = "can";
        canConfig = {
          BitRate = cfg.canBitrate;
          # Come back from bus-off on its own.
          RestartSec = "100ms";
        };
        linkConfig.RequiredForOnline = "no";
      };
    };

    # Serial udev rule for xbee
    services.udev.extraRules = ''
      KERNEL=="ttyUSB*", SUBSYSTEM=="tty", ATTRS{idVendor}=="0403", ATTRS{idProduct}=="6015", SYMLINK+="xboi"
      # Identify
      # Find the ATTRS with this command
      # udevadm info --attribute-walk --name=/dev/*
      # Set perms
      # Symlink it for a consistant name
    '';

    services.ksu_daq = {
      enable = true;
      inherit (cfg) vehicle;
      user = "nixos";
      recordingsDir = cfg.recordingsDir;
      port = 8765;
      # On the breakout the VectorNav's time arrives on CAN; over USB or UART it will come
      # through the logger's own VectorNav reader, which doesn't exist yet
      clockFromVectornav.enable = config.ksu.vectornav.connection == "breakout";
    };

    # can0 is the DAQ bus, at its bitrate (canBitrate)
    services.ksu_daq_control = {
      enable = cfg.control.enable;
      inherit (cfg) vehicle;
      user = "nixos";
    };

    services.data_offload_app = {
      enable = true;
      recordingsDir = cfg.recordingsDir;
    };
  };
}
