{ pkgs, ... }: {
  programs.bash.enable = true;
  programs.starship.enable = true;
  programs.zoxide.enable = true;
  programs.fzf.enable = true;
  programs.ssh.enable = true;
  home.packages = with pkgs; [
    foot
    helix
    lsd
  ];
}
