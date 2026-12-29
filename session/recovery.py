#!/usr/bin/python3 -IB
# SPDX-License-Identifier: GPL-3.0-or-later
"""Minimal recovery menu. Only the supervisor can perform the selected action."""
import argparse
import os
import sys
from pathlib import Path

APP = 'tuxintosh-recovery'
TEXT = {
    'session': ('Tuxintosh session', 'Return to macOS, restart it or leave this session.'),
    'emergency': ('Tuxintosh recovery', 'You opened the recovery menu. Choose how to continue.'),
    'freeze': ('Is macOS responding?', 'The desktop has stopped responding to checks. You can give it more time or restart it.'),
    'crash-loop': ('Automatic restarts paused', 'macOS stopped repeatedly. Choose a way to start again.'),
    'blocked': ('Another Mac is running', 'Close the other Mac before trying again. Only one session can use the Mac volume at a time.'),
    'cleanup': ('Waiting for macOS to stop', 'Some processes are still using the Mac volume. Try again in a moment.'),
    'stuck': ('macOS is still shutting down', 'This Mac has been closing for over two minutes. You can keep waiting or force it to stop.'),
    'startup': ('macOS didn’t start', 'The desktop did not finish starting. Choose a way to try again.'),
    'graphics': ('Graphics stopped responding', 'The graphics service stopped. You can restart macOS or try software graphics.'),
    'shutdown': ('macOS has stopped', 'Start macOS again or return to the login screen.'),
    'launcher': ('The launcher is unavailable', 'Check the installed version or choose another way to start.'),
    'legacy': ('Tuxintosh recovery', 'Choose how to start macOS.'),
}
CHOICES = {
    'resume':   ('go-previous', 'Return to macOS', 'Keep the current desktop open'),
    'restart':  ('view-refresh', 'Restart macOS', 'Start the current version with normal graphics'),
    'safe':     ('security-high', 'Safe mode', 'Use software graphics for this boot only'),
    'previous': ('view-restore', 'Previous version', 'Start the earlier build for this boot only'),
    'logout':   ('system-log-out', 'Log out', 'Return to the Linux login screen'),
    'wait':     ('preferences-system-time', 'Keep waiting', 'Give macOS more time to shut down safely'),
    'force':    ('process-stop', 'Force stop…', 'Review what will happen before continuing'),
}
CSS = b"""
window#rescue {
  background-color: #0e1219;
  background-image: linear-gradient(152deg, #1b2638, #101620 55%, #0c1016);
  color: #f7f9fe;
}
#rescue label { font-family: "Open Sans", "Ubuntu", sans-serif; }
#brand { color: #b2c3da; font-size: 12px; font-weight: 700; letter-spacing: 2px; }
#title { font-size: 26px; font-weight: 700; letter-spacing: -0.5px; color: #f5f8fc; }
#message { color: #c2cddf; font-size: 15px; }
#warning { color: #f7ce98; font-size: 13px; }
#guide { color: #a2b3ca; font-size: 13px; }
#rescue button {
  padding: 9px 16px; border: 2px solid transparent; border-radius: 14px;
  background-color: rgba(216,230,255,0.09); background-image: none;
  color: #f5f9ff; text-shadow: none; box-shadow: none; outline: none;
}
#rescue button:hover { background-color: rgba(216,230,255,0.15); }
#rescue button:focus { background-color: #213c60; border-color: #8fc4ff; }
#rescue button:active { background-color: #315988; }
#rescue button#danger { background-color: #87343c; }
#rescue button#danger:focus { border-color: #ffb5b9; }
#rescue button image { color: #bddcff; -gtk-icon-shadow: none; }
#rescue button label { font-size: 15px; font-weight: 600; color: #f7f9ff; }
#rescue button #detail { font-size: 12px; font-weight: 400; color: #c3d0e4; }
#rescue button:focus #detail { color: #dcecff; }
#rescue scrolledwindow, #rescue viewport { background-color: transparent; border: 0; }
"""


def options():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reason', choices=TEXT, default='session')
    parser.add_argument('--count', type=int, default=0)
    for flag in ('alive', 'no-safe', 'no-previous', 'test-render'):
        parser.add_argument('--' + flag, action='store_true')
    return parser.parse_args()


def menu(args):
    if args.reason == 'stuck':
        return {k: CHOICES[k] for k in ('wait', 'force')}
    choices = {}
    blocked = args.reason in ('blocked', 'cleanup')
    if blocked:
        choices['restart'] = ('view-refresh', 'Try again', 'Check whether the Mac volume is free')
    else:
        if args.alive:
            choices['resume'] = CHOICES['resume']
        choices['restart'] = CHOICES['restart']
        if not args.no_safe:
            choices['safe'] = CHOICES['safe']
        if not args.no_previous:
            choices['previous'] = CHOICES['previous']
    choices['logout'] = CHOICES['logout']
    return choices


def use_layer(window, background=False):
    """Optional native Wayland overlay when the guest owns Xwayland grabs."""
    if os.getenv('TUX_RECOVERY_LAYER') != '1' or not os.getenv('WAYLAND_DISPLAY'):
        return False
    import ctypes as c
    try:
        lib = c.CDLL('libgtk-layer-shell.so.0')
        lib.gtk_layer_is_supported.argtypes = []
        lib.gtk_layer_is_supported.restype = c.c_int
        if not lib.gtk_layer_is_supported():
            return False
        unpack = c.pythonapi.PyCapsule_GetPointer
        unpack.argtypes = (c.py_object, c.c_char_p)
        unpack.restype = c.c_void_p
        handle = unpack(window.__gpointer__, None)
        if not handle:
            return False
        functions = {'init_for_window': (), 'set_namespace': (c.c_char_p,),
                     'set_layer': (c.c_int,), 'set_keyboard_mode': (c.c_int,),
                     'set_anchor': (c.c_int, c.c_int)}
        for name, types in functions.items():
            f = getattr(lib, 'gtk_layer_' + name)
            f.restype = None
            f.argtypes = (c.c_void_p, *types)
    except (ValueError, AttributeError, OSError, TypeError):
        return False
    lib.gtk_layer_init_for_window(handle)
    lib.gtk_layer_set_namespace(handle, b"tuxintosh-status" if background else APP.encode())
    lib.gtk_layer_set_layer(handle, 0 if background else 3)          # GTK_LAYER_SHELL_LAYER_OVERLAY
    lib.gtk_layer_set_keyboard_mode(handle, 0 if background else 1)  # GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE
    for edge in range(4):
        lib.gtk_layer_set_anchor(handle, edge, 1)
    return True


def main():
    args = options()
    if args.test_render and os.getenv('TUX_TEST_DISPLAY') != '1':
        print('Test rendering requires a private display and TUX_TEST_DISPLAY=1.', file=sys.stderr)
        return 77
    import gi
    gi.require_version('Gtk', '3.0')
    gi.require_version('Gdk', '3.0')
    gi.require_version('GdkPixbuf', '2.0')
    gi.require_version('Pango', '1.0')
    from gi.repository import GLib
    GLib.set_prgname(APP)
    GLib.set_application_name('Tuxintosh Recovery')
    from gi.repository import Gdk, GdkPixbuf, Gtk, Pango
    if not Gtk.init_check(None)[0]:
        return 69
    Gdk.set_program_class(APP)
    win = Gtk.Window(title='Tuxintosh Recovery')
    win.set_name('rescue')
    win.set_decorated(False)
    win.set_modal(True)
    win.set_default_size(760, 660)
    layer = use_layer(win)
    if not layer:
        win.set_keep_above(True)
        win.fullscreen()
    provider = Gtk.CssProvider()
    provider.load_from_data(CSS)
    Gtk.StyleContext.add_provider_for_screen(win.get_screen(), provider,
                                             Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
    scroll = Gtk.ScrolledWindow()
    scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
    win.add(scroll)
    stack = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
    stack.set_halign(Gtk.Align.CENTER)
    stack.set_valign(Gtk.Align.CENTER)
    stack.set_border_width(22)
    scroll.add(stack)

    def label(parent, key, text, centered=True):
        item = Gtk.Label(label=text)
        item.set_name(key)
        item.set_xalign(0.5 if centered else 0)
        item.set_line_wrap(key != 'brand')
        item.set_line_wrap_mode(Pango.WrapMode.WORD_CHAR)
        item.set_max_width_chars(52)
        if centered:
            item.set_justify(Gtk.Justification.CENTER)
        parent.pack_start(item, False, False, 0)
        return item

    badge = Gtk.Box(spacing=9)
    badge.set_halign(Gtk.Align.CENTER)
    stack.pack_start(badge, False, False, 0)
    try:
        logo = GdkPixbuf.Pixbuf.new_from_file_at_scale(
            str(Path(__file__).with_name('logo.png')), 44, 44, True)
        win.set_icon(logo)
        badge.pack_start(Gtk.Image.new_from_pixbuf(logo), False, False, 0)
    except GLib.Error:
        print('Tuxintosh logo unavailable.', file=sys.stderr)
    label(badge, 'brand', 'TUXINTOSH')
    title, text = TEXT[args.reason]
    if args.reason == 'crash-loop' and args.count > 1:
        text = f'macOS has stopped {args.count} times in a row. Choose a way to start again.'
    heading = label(stack, 'title', title)
    message = label(stack, 'message', text)
    choices = menu(args)
    if args.reason == 'stuck':
        label(stack, 'warning', 'Forcing a stop will discard unsaved changes in this Mac.')
    elif args.alive or args.reason == 'cleanup':
        label(stack, 'warning', 'Restarting or logging out may lose unsaved work.')
    actions = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=7)
    actions.set_margin_top(10)
    stack.pack_start(actions, False, False, 0)
    buttons = {}
    labels = {}
    result = []
    confirming = False

    def select(action):
        nonlocal confirming
        if action not in choices or result or args.test_render:
            return
        if action == 'force':
            if not confirming:
                confirming = True
                heading.set_text('Force this Mac to stop?')
                message.set_text('Only this Tuxintosh session’s Mac will stop. Any files being saved could be damaged.')
                labels['force'][0].set_text('Force stop this Mac')
                labels['force'][1].set_text('Stop immediately and lose any unsaved work')
                button = buttons['force']
                button.set_name('danger')
                button.get_accessible().set_name('Force stop this Mac')
                button.get_accessible().set_description(labels['force'][1].get_text())
                buttons['wait'].grab_focus()
                button.set_sensitive(False)
                GLib.timeout_add(700, lambda: button.set_sensitive(True))
                return
            if not buttons['force'].get_sensitive():
                return
        result.append(action)
        Gtk.main_quit()

    for key, (icon, name, detail) in choices.items():
        button = Gtk.Button()
        buttons[key] = button
        button.set_can_focus(True)
        button.get_accessible().set_name(name)
        button.get_accessible().set_description(detail)
        row = Gtk.Box(spacing=14)
        button.add(row)
        row.pack_start(Gtk.Image.new_from_icon_name(icon + '-symbolic', Gtk.IconSize.LARGE_TOOLBAR), False, False, 0)
        note = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=1)
        row.pack_start(note, True, True, 0)
        labels[key] = (label(note, 'action', name, False), label(note, 'detail', detail, False))
        row.pack_end(Gtk.Image.new_from_icon_name('go-next-symbolic', Gtk.IconSize.MENU), False, False, 0)
        actions.pack_start(button, False, False, 0)
        button.connect('clicked', lambda _, k=key: select(k))
    guide = '↑ ↓  Choose      Enter  Confirm'
    if 'resume' in choices:
        guide += '      Esc  Return'
    elif 'wait' in choices:
        guide += '      Esc  Keep waiting'
    label(stack, 'guide', guide).set_margin_top(8)

    def keypress(_, ev):
        keys = list(buttons)
        active = next((k for k in keys if buttons[k].is_focus()), None)
        if ev.keyval == Gdk.KEY_Escape:
            select('wait' if 'wait' in choices else 'resume')
        elif ev.keyval in (Gdk.KEY_Up, Gdk.KEY_Down):
            delta = 1 if ev.keyval == Gdk.KEY_Down else -1
            idx = (keys.index(active) + delta) % len(keys) if active else 0
            buttons[keys[idx]].grab_focus()
        elif ev.keyval in (Gdk.KEY_Return, Gdk.KEY_KP_Enter):
            select(active)
        else:
            return False
        return True

    def close(*_):
        select('wait' if 'wait' in choices else 'resume')
        return True

    def validate():
        if win.get_mapped() and all(b.get_mapped() and b.get_allocated_height() > 12 for b in buttons.values()):
            result.append('rendered')
        Gtk.main_quit()
        return False

    win.connect('delete-event', close)
    win.connect('key-press-event', keypress)
    win.show_all()
    if not layer:
        win.present()
    next(iter(buttons.values())).grab_focus()
    if args.test_render:
        GLib.timeout_add(700, validate)
    Gtk.main()
    win.destroy()
    if not result:
        return 1
    print(result[0], flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
