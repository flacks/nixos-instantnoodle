{
  alsa-ucm-conf,
  lib,
  voiceCall ? false,
}:

alsa-ucm-conf.overrideAttrs (old: {
  installPhase =
    old.installPhase
    + ''
      mkdir -p $out/share/alsa/ucm2/OnePlus $out/share/alsa/ucm2/conf.d/sm8250
      install -m 0644 ${./OnePlus8.conf} $out/share/alsa/ucm2/OnePlus/OnePlus8.conf
      cp ${./HiFi.conf} $out/share/alsa/ucm2/OnePlus/HiFi.conf
      cp ${./Speaker.conf} $out/share/alsa/ucm2/OnePlus/Speaker.conf
      ln -s ../../OnePlus/OnePlus8.conf $out/share/alsa/ucm2/conf.d/sm8250/OnePlus8.conf
    ''
    + lib.optionalString voiceCall ''
      cp ${./VoiceCall.conf} $out/share/alsa/ucm2/OnePlus/VoiceCall.conf
      cp ${./Earpiece.conf} $out/share/alsa/ucm2/OnePlus/Earpiece.conf
      cat >> $out/share/alsa/ucm2/OnePlus/OnePlus8.conf <<'EOF'

      SectionUseCase."Voice Call" {
        File "/OnePlus/VoiceCall.conf"
        Comment "OnePlus 8 voice call"
      }
      EOF
    '';
})
