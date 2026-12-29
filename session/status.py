#!/usr/bin/python3 -IB
# SPDX-License-Identifier: GPL-3.0-or-later
"""Brief background while the next Mac starts or stops. Never takes input."""
from pathlib import Path
import runpy, sys, gi
gi.require_version('Gtk', '3.0')
gi.require_version('Gdk', '3.0')
gi.require_version('GdkPixbuf', '2.0')
from gi.repository import GLib
GLib.set_prgname('tuxintosh-status')
from gi.repository import Gtk, GdkPixbuf, Gdk
here = Path(__file__).resolve().parent
ui = runpy.run_path(str(here / 'recovery.py'))
win = Gtk.Window()
win.set_name('rescue')
win.set_accept_focus(False)
if not ui['use_layer'](win, True):
    sys.exit(0)
provider = Gtk.CssProvider()
provider.load_from_data(ui['CSS'])
Gtk.StyleContext.add_provider_for_screen(win.get_screen(), provider, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
box.set_halign(Gtk.Align.CENTER)
box.set_valign(Gtk.Align.CENTER)
win.add(box)
box.add(Gtk.Image.new_from_pixbuf(GdkPixbuf.Pixbuf.new_from_file_at_scale(str(here / 'logo.png'), 108, 108, True)))
text = {'start':'Starting macOS…', 'restart':'Reopening macOS…', 'stop':'Closing macOS…'}[sys.argv[1]]
hint = 'Ctrl + Alt + Esc    Recovery      ·      Ctrl + Alt + Delete    Session menu'
for name, label in [('brand', 'TUXINTOSH'), ('title', text), ('guide', hint if sys.argv[1] != 'stop' else 'Waiting for your Mac to shut down safely')]:
    w = Gtk.Label(label=label)
    w.set_name(name)
    box.add(w)
win.show_all()
Gtk.main()
