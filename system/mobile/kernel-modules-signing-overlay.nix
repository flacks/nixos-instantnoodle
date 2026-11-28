_final: prev:
let
  certificateMerge = ''
    cp --no-preserve=mode,ownership --remove-destination \
      -- "$(readlink -f modules.cer)" modules.cer
    sed "1,$(wc -l < modules.order)d; s/\.ko.*/.ko.cer/" modules.dep \
        | xargs -d'\n' cat >> modules.cer
  '';
  indentMerge =
    padding:
    builtins.replaceStrings [ "\n" ] [ "\n${padding}" ] (prev.lib.removeSuffix "\n" certificateMerge);
in
{
  aggregateModules =
    modules:
    (prev.aggregateModules modules).overrideAttrs (
      old:
      prev.lib.optionalAttrs (old ? postBuild) {
        # The phone kernel has no certificate bundle. Keep depmod and preserve
        # certificate merging whenever a bundle is present.
        postBuild =
          builtins.replaceStrings
            [ (indentMerge "    ") ]
            [
              "if [[ -e modules.cer || -L modules.cer ]]; then\n        ${indentMerge "        "}\n    fi"
            ]
            old.postBuild;
      }
    );
}
