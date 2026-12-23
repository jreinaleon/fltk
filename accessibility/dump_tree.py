#!/usr/bin/env python3
# Prints what AT-SPI sees of a program: dump_tree.py PROGRAM_NAME
import sys
import pyatspi


def find(name):
    for app in pyatspi.Registry.getDesktop(0):
        if app and app.name == name:
            return app
    return None


def show(node, depth=0):
    states = node.getState()
    flags = [n for s, n in ((pyatspi.STATE_FOCUSED, "focused"),
                            (pyatspi.STATE_CHECKED, "checked"),
                            (pyatspi.STATE_SELECTED, "selected"),
                            (pyatspi.STATE_EXPANDED, "expanded"),
                            (pyatspi.STATE_EDITABLE, "editable"))
             if states.contains(s)]
    line = "%s%s %r" % ("  " * depth, node.getRoleName(), node.name)
    try:
        text = node.queryText()
        line += " text=%r caret=%d" % (text.getText(0, -1), text.caretOffset)
    except NotImplementedError:
        pass
    try:
        value = node.queryValue()
        line += " value=%g [%g..%g]" % (value.currentValue, value.minimumValue,
                                        value.maximumValue)
    except NotImplementedError:
        pass
    print(line, " ".join(flags))
    for child in node:
        if child:
            show(child, depth + 1)


if __name__ == "__main__":
    app = find(sys.argv[1] if len(sys.argv) > 1 else "a11y_demo")
    if not app:
        sys.exit("program not found")
    show(app)
