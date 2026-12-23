#!/usr/bin/env python3
# Drives a11y_demo through AT-SPI, as a screen reader would, and checks what the
# program answers. Usage: test.py PATH_TO_a11y_demo
# Needs an accessibility bus with org.a11y.Status IsEnabled (see README.md).
import subprocess
import sys
import threading
import time

import pyatspi
from gi.repository import Atspi

lines = []
failures = 0


def walk(node):
    yield node
    for child in node:
        if child:
            yield from walk(child)


def app():
    for a in pyatspi.Registry.getDesktop(0):
        if a and a.name == "a11y_demo":
            a.clearCache()
            return a
    return None


def find(role=None, name=None, wait=3.0):
    end = time.time() + wait
    while True:
        a = app()
        if a:
            try:
                for n in walk(a):
                    if (role is None or n.getRoleName() == role) and \
                       (name is None or n.name == name):
                        return n
            except Exception:  # the tree changed while it was walked
                pass
        if time.time() > end:
            return None
        time.sleep(0.2)


def check(what, ok):
    global failures
    print(("ok   " if ok else "FAIL ") + what, flush=True)
    if not ok:
        failures += 1


def act(node, action="click"):
    a = node.queryAction()
    names = [a.getName(i) for i in range(a.nActions)]
    a.doAction(names.index(action) if action in names else 0)
    time.sleep(0.4)


def said(text):
    return any(text == l for l in lines)


def state(node, s):
    node.clearCache()
    return node.getState().contains(s)


def text_of(node):
    node.clearCache()
    return node.queryText().getText(0, -1)


def main(program):
    global failures
    demo = subprocess.Popen([program], stdout=subprocess.PIPE, text=True)
    threading.Thread(target=lambda: [lines.append(l.rstrip("\n")) for l in demo.stdout],
                     daemon=True).start()
    check("program in the tree", find("frame", "Accessibility demo", 10) is not None)

    button = find("push button", "Rename")
    act(button)
    check("button click runs the callback", said("callback rename"))
    box = find("check box", "Remember")
    act(box)
    check("check box click", said("callback remember") and state(box, pyatspi.STATE_CHECKED))

    name = find("entry", "Name:")
    name.queryComponent().grabFocus()
    time.sleep(0.4)
    check("focus moves", state(name, pyatspi.STATE_FOCUSED))
    name.queryEditableText().setTextContents("Ana María")
    time.sleep(0.4)
    check("set the text of an input", said("callback input Ana María") and
          text_of(name) == "Ana María")
    name.queryText().setCaretOffset(2)
    time.sleep(0.4)
    name.clearCache()
    check("move the caret", name.queryText().caretOffset == 2)
    notes = find("entry", "Notes:")
    start = Atspi.Text.get_string_at_offset(notes, 14, Atspi.TextGranularity.LINE)
    check("read a line of a multiline input", start.content == "second line\n")
    word = Atspi.Text.get_string_at_offset(notes, 7, Atspi.TextGranularity.WORD)
    check("read a word", word.content.strip() == "line")

    slider = find("slider", "Volume")
    slider.queryValue().currentValue = 80
    time.sleep(0.4)
    slider.clearCache()
    check("set a slider", said("callback volume") and slider.queryValue().currentValue == 80)
    spin = find("spin button", "Copies:")
    spin.queryValue().currentValue = 5
    time.sleep(0.4)
    check("set a spinner", said("callback copies"))

    combo = find("combo box", "Color:")
    check("a choice tells its value", combo.description == "Red")
    act(combo)
    item = find("menu item", "Green")
    check("a choice opens its menu", item is not None)
    if item:
        act(item)
    check("pick an item of the menu", said("callback color"))
    check("the menu is gone", find("menu item", "Green", 0.5) is None)
    combo.clearCache()
    check("and then the new one", combo.description == "Green")

    act(find("menu item", "File"))
    save = find("menu item", "Save")
    check("menu bar opens a menu", save is not None)
    if save:
        save.queryComponent().grabFocus()
        time.sleep(0.4)
        check("highlighting an item does not run it",
              state(save, pyatspi.STATE_FOCUSED) and not said("callback save"))
        act(save)
    check("menu item runs its callback", said("callback save"))

    act(find("page tab", "Lists"))
    fruit = find("list item", "Cherry") or find(name="Cherry")
    check("change tab", fruit is not None)
    if fruit:
        act(fruit)
    check("pick a line of a browser", said("callback browser") and
          state(fruit, pyatspi.STATE_SELECTED))
    sound = find(name="Sound")
    act(sound)
    check("check browser", said("callback checks") and state(sound, pyatspi.STATE_CHECKED))
    home = find("tree item", "Home")
    check("tree items", home is not None and find("tree item", "Music") is not None)
    music = find("tree item", "Music")
    act(music)
    check("select a tree item", said("callback tree") and state(music, pyatspi.STATE_SELECTED))
    editor = find("entry", "Editor")
    editor.queryEditableText().setTextContents("new text\n")
    time.sleep(0.4)
    check("text editor", text_of(editor) == "new text\n")
    doc = find("document frame") or find("document web") or find(name="Help")
    check("help view text", doc is not None and "A paragraph & more." in text_of(doc))
    check("table cells", find(name="cell 2.1") is not None)

    check("the program is still running", demo.poll() is None)
    demo.terminate()
    time.sleep(1)
    check("the program leaves the tree", app() is None)
    print("%d failures" % failures)
    if failures:
        print("\n".join(lines))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
