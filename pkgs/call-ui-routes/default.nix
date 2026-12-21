{
  package,
  python3,
  dbus,
  xvfb-run,
  glibcLocales,
  adwaita-icon-theme,
}:

package.overrideAttrs (
  old:
  {
    nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ python3 ];
    nativeCheckInputs = (old.nativeCheckInputs or [ ]) ++ [
      dbus
      xvfb-run
      # GTK 4 aborts in gtk_test_init when it cannot set the test locale.
      glibcLocales
    ];
    postPatch =
      (old.postPatch or "")
      + ''
        # Phosh pins libcall-ui separately; Calls vendors its GTK4 successor.
        # Both compile these same sources, with only the GTK widget API adapted.
        if test -L subprojects/libcall-ui; then
          call_ui_source=$(readlink subprojects/libcall-ui)
          rm subprojects/libcall-ui
          cp -r "$call_ui_source" subprojects/libcall-ui
          chmod -R u+w subprojects/libcall-ui
        fi
        cp ${./cui-audio-routes.c} subprojects/libcall-ui/src/cui-audio-routes.c
        cp ${./cui-audio-routes.h} subprojects/libcall-ui/src/cui-audio-routes.h
        cp ${./cui-audio-route-button.c} subprojects/libcall-ui/src/cui-audio-route-button.c
        cp ${./cui-audio-route-button.h} subprojects/libcall-ui/src/cui-audio-route-button.h
        cp ${./test-routes.c} subprojects/libcall-ui/tests/test-routes.c
        cp ${./test-display.c} subprojects/libcall-ui/tests/test-routes-display.c
        cp ${./test-menu.c} subprojects/libcall-ui/tests/test-routes-menu.c
        python3 -B ${./prepare.py} subprojects/libcall-ui
        patch -d subprojects/libcall-ui -p1 < ${./held-status.patch}
      ''
      + (
        if old.pname == "calls" then
          ''
              cp ${./test-mm-lifetime.c} tests/test-mm-lifetime.c
              cp ${./test-call-waiting.c} tests/test-call-waiting.c
              cat >> tests/meson.build <<'EOF'
            if get_option('tests')
              mm_lifetime = executable('mm-lifetime',
                ['test-mm-lifetime.c', '../plugins/provider/mm/calls-mm-call.c'],
                dependencies: calls_deps + mm_deps,
                link_with: [calls_vala, libcalls],
                include_directories: [calls_includes, include_directories('../plugins/provider/mm')])
              test('mm-lifetime', mm_lifetime, env: test_env)
              waiting = executable('call-waiting',
                ['test-call-waiting.c', 'mock-call.c', '../plugins/provider/mm/calls-mm-call.c'],
                calls_resources, dependencies: calls_deps + mm_deps,
                link_with: [calls_vala, libcalls],
                include_directories: [calls_includes, include_directories('../plugins/provider/mm')])
              test('call-waiting', find_program('xvfb-run'),
                args: ['-a', '-s', '-screen 0 540x1200x24', dbus_run_session.full_path(), waiting.full_path()],
                env: test_env, depends: waiting)
            endif
            EOF
          ''
        else
          ""
      );
    postCheck = (old.postCheck or "") + ''
      G_DEBUG=fatal-warnings ${dbus}/bin/dbus-run-session \
        --config-file=${dbus}/share/dbus-1/session.conf -- \
        ./subprojects/libcall-ui/tests/call-route-model
      G_DEBUG=fatal-warnings GTK_A11Y=none NO_AT_BRIDGE=1 GSETTINGS_BACKEND=memory GIO_USE_VFS=local \
        ${dbus}/bin/dbus-run-session \
        --config-file=${dbus}/share/dbus-1/session.conf -- xvfb-run -a \
        ./subprojects/libcall-ui/tests/call-route-display
      G_DEBUG=fatal-warnings GTK_A11Y=none NO_AT_BRIDGE=1 GSETTINGS_BACKEND=memory GIO_USE_VFS=local \
        ${dbus}/bin/dbus-run-session \
        --config-file=${dbus}/share/dbus-1/session.conf -- xvfb-run -a \
        ./subprojects/libcall-ui/tests/call-route-menu
    '';
  }
  // (
    if old.pname == "calls" then
      {
        preCheck = (old.preCheck or "") + ''
          export XDG_DATA_DIRS="${adwaita-icon-theme}/share:''${XDG_DATA_DIRS:-}"
        '';
        patches = (old.patches or [ ]) ++ [
          ./mm-object-lifetime.patch
          ./mm-local-ringback.patch
          ./call-waiting.patch
          ./mm-waiting.patch
          ./dialog.patch
        ];
      }
    else
      { }
  )
)
