{ runCommand, package }:

# Keep the original schema directory name so GLib's schema-path helper works.
# Copy instead of linking: a symlink would retain the application's closure.
runCommand package.name { allowedReferences = [ ]; } ''
  mkdir -p "$out/share/gsettings-schemas"
  cp -rL ${package}/share/gsettings-schemas/${package.name} \
    "$out/share/gsettings-schemas/"
''
