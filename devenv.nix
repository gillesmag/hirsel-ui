{ pkgs, inputs, ... }:

{
  packages = [
    inputs.hirsel-lint.packages.${pkgs.stdenv.hostPlatform.system}.default
  ];
}
