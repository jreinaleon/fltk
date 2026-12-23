# Screen reader support through AccessKit

FLTK programs publish their widgets to AT-SPI, so that Orca and other AT-SPI
clients can read and drive them. It uses [AccessKit](https://github.com/AccessKit)
through its C interface, [accesskit-c](https://github.com/AccessKit/accesskit-c).

## Build

    cmake -S . -B build -DFLTK_OPTION_ACCESSKIT=ON

It is off by default, is for Unix only and needs `cargo` (Rust 1.87 or later).
accesskit-c 0.24.0 is downloaded while configuring, or taken from a local copy
with `-DACCESSKIT_C_DIR=DIR`; its crates are downloaded by cargo.

A program needs nothing: the first `Fl_Window::show()` starts it, and
`FLTK_ACCESSIBILITY=0` turns it off. Until something asks (the session says
`org.a11y.Status IsEnabled`) no tree is built.

## What is published

- Windows and dialogs, groups, scrolls, labels and images.
- Buttons, check, radio and toggle buttons, with their shortcuts.
- Inputs of all kinds and text displays and editors, with cursor, selection,
  lines and words. A secret input only tells its number of characters.
- Choices, menu buttons, menu bars and the open popup menus.
- Sliders, scrollbars, counters, dials, rollers, value inputs and outputs,
  spinners and progress bars.
- Tabs, browsers, check browsers, trees, tables, help views and terminals.
- Tooltips, as the name of a widget without label or as its description.

The reader can press buttons, move the focus, set the text, cursor and value of
a control, use menus, change tabs, and select, open and close items.

`FL/fl_accessibility.H` is for what FLTK cannot know: the name of a control that
only shows a picture, the text of the cells a table draws, and messages to be
said when nothing moves the focus. It does nothing when the option is off.

## Limits

- Widgets that a program draws itself are only seen through their label, tooltip
  or `fl_accessible_name()`.
- Of very long contents only the part around the current line is published
  (500 items, 600 lines).
- Positions are relative to the window (Wayland gives no screen position), and
  lists, menus and tables give their items the rectangle of the whole control.
- Links of a help view and the styles of text are not published.
- To read the keys of the screen reader itself (Orca's commands) the compositor
  has to cooperate; that is outside FLTK.

## Test

`demo.cxx` has most widgets, `test.py` drives it as a screen reader would and
`dump_tree.py NAME` prints what AT-SPI sees of a program. Both scripts need
python3-pyatspi, a session bus and accessibility enabled:

    dbus-send --session --dest=org.a11y.Bus /org/a11y/bus \
      org.freedesktop.DBus.Properties.Set string:org.a11y.Status \
      string:IsEnabled variant:boolean:true
    g++ accessibility/demo.cxx -o a11y_demo $(build/fltk-config --cxxflags --ldstaticflags)
    accessibility/test.py ./a11y_demo

Tested on headless sway 1.9 with at-spi2-core 2.52: the 28 checks of `test.py`,
also with AddressSanitizer and UBSan, and Orca 46 speaking the focused controls,
menus, lists, trees and the editor. **Not tried on a real screen.**
