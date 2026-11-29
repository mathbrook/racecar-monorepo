# dbcc (github.com/howerj/dbcc): DBC to C, what the firmware's can_lib is
# generated with. Pinned at the commit ksu-ms-dbc's release container
# (ghcr.io/mathbrook/ccoderdbc, built 2024-02) cloned, so the code is the same
# as the releases'.
{ stdenv, fetchFromGitHub }:

stdenv.mkDerivation {
  pname = "dbcc";
  version = "1.2.1-unstable-2023-09-05";

  src = fetchFromGitHub {
    owner = "howerj";
    repo = "dbcc";
    rev = "a6a9a3dafc8722e2351fccd8712570f44b5913bf";
    sha256 = "03rpjnl6f9129xmdx6jqy7sycz7phjkf54bcwg1djd6dkhg7bvf9";
  };

  buildFlags = [ "dbcc" ];
  installPhase = "install -Dm755 dbcc $out/bin/dbcc";
}
