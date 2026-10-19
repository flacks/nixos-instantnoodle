#!/usr/bin/env python3
"""Test the patched lockscreen helper against real GTK3 and headless Phoc.

Run with native pkg-config, a C compiler, GTK3, Phoc, wvkbd and the input-method
monitor available. Set TMPDIR to a scratch filesystem. The source argument is
the patched lockscreen.c, so this executes the actual production helper.
"""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile


def session(client, keyboard, monitor, directory):
    """Run inside Phoc's isolated Wayland session, without a real keyboard."""
    with (directory / "focus.log").open("w") as events:
        children = []
        try:
            children.append(subprocess.Popen([keyboard, "--hidden"]))
            children.append(subprocess.Popen([monitor], stdout=events))
            subprocess.run([client], check=True, timeout=20)
        finally:
            for child in children:
                if child.poll() is None:
                    child.terminate()
                child.wait(timeout=5)
    lines = (directory / "focus.log").read_text().splitlines()
    assert lines.count("active") >= 10, lines
    assert lines.count("inactive") >= 10, lines
    print("PASS: focused entry switches and Wayland activation", flush=True)


def main():
    if sys.argv[1:2] == ["--session"]:
        session(*sys.argv[2:5], Path(sys.argv[5]))
        return
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--phoc", required=True)
    parser.add_argument("--keyboard", required=True)
    parser.add_argument("--monitor", required=True)
    args = parser.parse_args()
    source = args.source.read_text()
    start = source.index("static void\nset_entry_im_module (")
    end = source.index("\n}\n", start) + 3
    helper = source[start:end]
    test = r'''
#include <gtk/gtk.h>

@HELPER@

static GtkWidget *window, *entry, *other;
static unsigned int cycles;

static gboolean finish(gpointer data)
{
  (void)data;
  gtk_main_quit();
  return G_SOURCE_REMOVE;
}

static gboolean step(gpointer data)
{
  const char *module = (++cycles % 2) ? "gtk-im-context-none" : NULL;
  int start, end;

  (void)data;
  gtk_editable_select_region(GTK_EDITABLE(entry), 1, 3);
  set_entry_im_module(entry, module);
  g_assert_true(gtk_window_get_focus(GTK_WINDOW(window)) == entry);
  g_assert_true(gtk_editable_get_selection_bounds(GTK_EDITABLE(entry), &start, &end));
  g_assert_cmpint(start, ==, 1);
  g_assert_cmpint(end, ==, 3);

  /* A redundant visibility callback must leave the same focused entry alone. */
  set_entry_im_module(entry, module);
  g_assert_true(gtk_window_get_focus(GTK_WINDOW(window)) == entry);

  if (cycles < 20)
    return G_SOURCE_CONTINUE;

  gtk_widget_grab_focus(other);
  set_entry_im_module(entry, "gtk-im-context-none");
  g_assert_true(gtk_window_get_focus(GTK_WINDOW(window)) == other);
  g_timeout_add(500, finish, NULL);
  return G_SOURCE_REMOVE;
}

int main(int argc, char **argv)
{
  GtkWidget *box;

  gtk_init(&argc, &argv);
  window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  entry = gtk_entry_new();
  other = gtk_entry_new();
  gtk_entry_set_text(GTK_ENTRY(entry), "test only");
  gtk_entry_set_visibility(GTK_ENTRY(entry), FALSE);
  gtk_container_add(GTK_CONTAINER(window), box);
  gtk_container_add(GTK_CONTAINER(box), entry);
  gtk_container_add(GTK_CONTAINER(box), other);
  gtk_window_set_default_size(GTK_WINDOW(window), 540, 600);
  gtk_widget_show_all(window);
  gtk_widget_grab_focus(entry);
  g_timeout_add(500, step, NULL);
  gtk_main();
  g_assert_cmpuint(cycles, ==, 20);
  gtk_widget_destroy(window);
  return 0;
}
'''.replace("@HELPER@", helper)
    with tempfile.TemporaryDirectory(prefix="phosh-entry-im-") as temporary:
        directory = Path(temporary)
        client = directory / "client"
        (directory / "client.c").write_text(test)
        flags = shlex.split(subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "gtk+-3.0"], text=True))
        subprocess.run([os.environ.get("CC", "cc"), "-Wall", "-Wextra", "-Werror",
                        str(directory / "client.c"), *flags, "-o", str(client)], check=True)
        env = os.environ | {
            "XDG_RUNTIME_DIR": temporary,
            "XDG_CACHE_HOME": temporary,
            "WLR_BACKENDS": "headless",
            "WLR_RENDERER": "pixman",
            "WLR_HEADLESS_OUTPUTS": "1",
            "GDK_BACKEND": "wayland",
            "GSETTINGS_BACKEND": "memory",
            "NO_AT_BRIDGE": "1",
        }
        command = shlex.join([sys.executable, str(Path(__file__).resolve()), "--session",
                              str(client), args.keyboard, args.monitor, temporary])
        result = subprocess.run([args.phoc, "--no-xwayland", "--socket", "test-entry-im",
                                 "-E", command], env=env, capture_output=True,
                                text=True, timeout=30)
        print(result.stdout, end="")
        print(result.stderr, end="", file=sys.stderr)
        # Phoc can return zero when its session dies with SIGSEGV.
        assert result.returncode == 0 and "PASS: focused entry switches" in result.stdout


if __name__ == "__main__":
    main()
