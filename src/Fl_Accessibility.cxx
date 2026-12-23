//
// Accessibility (screen reader support) for the Fast Light Tool Kit (FLTK).
//
// Copyright 2026 by Bill Spitzak and others.
//
// This library is free software. Distribution and use rights are outlined in
// the file "COPYING" which should have been included with this file.  If this
// file is missing or damaged, see the license at:
//
//     https://www.fltk.org/COPYING.php
//
// Please see the following page on how to report bugs and issues:
//
//     https://www.fltk.org/bugs.php
//

// The widgets of the shown windows are published to AT-SPI through AccessKit
// (accesskit-c). Nothing is done until a screen reader asks: then, before FLTK
// waits for events, the tree of each window is built again and only the nodes
// that changed are sent. AccessKit calls its handlers from its own thread, so
// they only take note of what happened and wake the FLTK loop through a pipe.
// Apart from the open menus (see Fl_Menu.cxx) only the public API of the
// widgets is used.

#include <FL/fl_accessibility.H>
#include <FL/Fl_Widget.H>
#include <FL/Fl.H>
#include <FL/Fl_Table.H>

#include <map>
#include <string>

// What the program adds about its own widgets. The tracker notices when the
// widget is deleted, so that a new one at the same address inherits nothing.
namespace {
struct Extra {
  Fl_Widget_Tracker *alive;
  std::string name, description;
  Fl_Accessible_Cell *cell;
};
std::map<Fl_Widget*, Extra> extras;

Extra *extra_of(Fl_Widget *w, bool create) {
  std::map<Fl_Widget*, Extra>::iterator it = extras.find(w);
  if (it != extras.end()) {
    if (it->second.alive->exists()) return &it->second;
    delete it->second.alive;
    extras.erase(it);
  }
  if (!create || !w) return 0;
  Extra &e = extras[w];
  e.alive = new Fl_Widget_Tracker(w);
  e.cell = 0;
  return &e;
}
} // namespace

void fl_accessible_name(Fl_Widget *w, const char *name) {
  Extra *e = extra_of(w, true);
  if (e) e->name = name ? name : "";
}

void fl_accessible_description(Fl_Widget *w, const char *text) {
  Extra *e = extra_of(w, true);
  if (e) e->description = text ? text : "";
}

void fl_accessible_table(Fl_Table *table, Fl_Accessible_Cell *cell) {
  Extra *e = extra_of(table, true);
  if (e) e->cell = cell;
}

#ifndef FLTK_HAVE_ACCESSKIT

void fl_accessible_announce(const char *) {}
bool fl_accessible_active() { return false; }

#else // FLTK_HAVE_ACCESSKIT

#include "Fl_Accessibility.H"
#include <accesskit.h>

#include <FL/Fl.H>
#include <FL/Fl_Window.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Light_Button.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Input_.H>
#include <FL/Fl_Value_Input.H>
#include <FL/Fl_Value_Output.H>
#include <FL/Fl_Valuator.H>
#include <FL/Fl_Slider.H>
#include <FL/Fl_Scrollbar.H>
#include <FL/Fl_Spinner.H>
#include <FL/Fl_Progress.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Scroll.H>
#include <FL/Fl_Menu_.H>
#include <FL/Fl_Menu_Bar.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Browser.H>
#include <FL/Fl_Check_Browser.H>
#include <FL/Fl_Tree.H>
#include <FL/Fl_Text_Display.H>
#include <FL/Fl_Text_Editor.H>
#include <FL/Fl_Help_View.H>
#include <FL/Fl_Terminal.H>
#include <FL/fl_draw.H>
#include <FL/fl_utf8.h>

#include <atomic>
#include <mutex>
#include <set>
#include <vector>
#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace {

// Limits for what is published of very long contents: the part around the
// current line, so that a big file or list does not stall the program.
const int MAX_ITEMS = 500;
const int MAX_TEXT_LINES = 600;
const int MAX_RUN = 200; // characters of a text run (word starts are bytes)

typedef accesskit_node_id Id;

// What an id stands for, to carry out the actions of the screen reader
enum Kind { WIDGET, ITEM, MENU_ITEM, BAR_ITEM, TEXT_RUN, ANNOUNCEMENT };

struct Target {
  Kind kind;
  Fl_Widget *widget;
  void *item;   // Fl_Tree_Item
  int index;    // line, tab, menu item...
  int sub;      // column, menu level...
};

struct Run {
  Id id;
  int start, end; // byte offsets in the text of the widget
};

struct Node {
  Id id;
  accesskit_role role;
  std::string label, value, description, shortcut;
  bool has_value, has_numeric, disabled, read_only, modal, live, multiline;
  double numeric, min, max, step;
  int toggled, selected, expanded; // -1: does not apply
  int level, position, size, rows, cols, row, col;
  double x, y, w, h;
  unsigned actions;
  std::vector<Id> children;
  // text runs
  std::vector<uint8_t> lengths, words;
  Id previous, next;
  // selection of a text widget
  bool has_selection;
  Id anchor_run, focus_run;
  int anchor_char, focus_char;

  Node() : id(0), role(ACCESSKIT_ROLE_GENERIC_CONTAINER), has_value(false), has_numeric(false),
    disabled(false), read_only(false), modal(false), live(false), multiline(false),
    numeric(0), min(0), max(0), step(0), toggled(-1), selected(-1), expanded(-1),
    level(0), position(0), size(0), rows(0), cols(0), row(-1), col(-1),
    x(0), y(0), w(0), h(0), actions(0), previous(0), next(0), has_selection(false),
    anchor_run(0), focus_run(0), anchor_char(0), focus_char(0) {}

  void can(accesskit_action a) { actions |= 1u << a; }

  // everything that is sent, to detect changes
  std::string signature() const {
    char buf[512];
    snprintf(buf, sizeof(buf), "%d %d%d%d%d%d%d %g %g %g %g %d %d %d %d %d %d %d %d %d %d "
             "%g %g %g %g %u %llu %llu %d %llu %llu %d %d\n",
             (int)role, (int)has_value, (int)has_numeric, (int)disabled, (int)read_only,
             (int)modal, (int)live, numeric, min, max, step, toggled, selected, expanded,
             level, position, size, rows, cols, row, col, x, y, w, h, actions,
             (unsigned long long)previous, (unsigned long long)next, (int)has_selection,
             (unsigned long long)anchor_run, (unsigned long long)focus_run,
             anchor_char, focus_char);
    std::string s = buf;
    s += label; s += '\1'; s += value; s += '\1'; s += description; s += '\1'; s += shortcut;
    s += '\1';
    for (size_t i = 0; i < children.size(); i++) {
      snprintf(buf, sizeof(buf), "%llu,", (unsigned long long)children[i]);
      s += buf;
    }
    for (size_t i = 0; i < words.size(); i++) { s += (char)words[i]; }
    return s;
  }

  accesskit_node *make() const {
    accesskit_node *n = accesskit_node_new(role);
    if (!label.empty()) accesskit_node_set_label(n, label.c_str());
    if (has_value) accesskit_node_set_value(n, value.c_str());
    if (!description.empty()) accesskit_node_set_description(n, description.c_str());
    if (!shortcut.empty()) accesskit_node_set_keyboard_shortcut(n, shortcut.c_str());
    if (has_numeric) {
      accesskit_node_set_numeric_value(n, numeric);
      accesskit_node_set_min_numeric_value(n, min);
      accesskit_node_set_max_numeric_value(n, max);
      if (step > 0) accesskit_node_set_numeric_value_step(n, step);
    }
    if (disabled) accesskit_node_set_disabled(n);
    if (read_only) accesskit_node_set_read_only(n);
    if (modal) accesskit_node_set_modal(n);
    if (live) accesskit_node_set_live(n, ACCESSKIT_LIVE_POLITE);
    if (toggled >= 0)
      accesskit_node_set_toggled(n, toggled ? ACCESSKIT_TOGGLED_TRUE : ACCESSKIT_TOGGLED_FALSE);
    if (selected >= 0) accesskit_node_set_selected(n, selected != 0);
    if (expanded >= 0) accesskit_node_set_expanded(n, expanded != 0);
    if (level) accesskit_node_set_level(n, level);
    if (size) {
      accesskit_node_set_position_in_set(n, position);
      accesskit_node_set_size_of_set(n, size);
    }
    if (rows) accesskit_node_set_row_count(n, rows);
    if (cols) accesskit_node_set_column_count(n, cols);
    if (row >= 0) accesskit_node_set_row_index(n, row);
    if (col >= 0) accesskit_node_set_column_index(n, col);
    if (w > 0 && h > 0) {
      accesskit_rect r = { x, y, x + w, y + h };
      accesskit_node_set_bounds(n, r);
    }
    for (int a = 0; a < 32; a++)
      if (actions & (1u << a)) accesskit_node_add_action(n, (accesskit_action)a);
    if (!children.empty()) accesskit_node_set_children(n, children.size(), &children[0]);
    if (role == ACCESSKIT_ROLE_TEXT_RUN) {
      static const uint8_t none = 0;
      accesskit_node_set_character_lengths(n, lengths.size(), lengths.empty() ? &none : &lengths[0]);
      accesskit_node_set_word_starts(n, words.size(), words.empty() ? &none : &words[0]);
      accesskit_node_set_text_direction(n, ACCESSKIT_TEXT_DIRECTION_LEFT_TO_RIGHT);
      if (previous) accesskit_node_set_previous_on_line(n, previous);
      if (next) accesskit_node_set_next_on_line(n, next);
    }
    if (has_selection) {
      accesskit_text_selection s;
      s.anchor.node = anchor_run; s.anchor.character_index = anchor_char;
      s.focus.node = focus_run; s.focus.character_index = focus_char;
      accesskit_node_set_text_selection(n, s);
    }
    return n;
  }
};

// The tree of one window while it is built
struct Tree {
  std::vector<Node> nodes;
  Id focus;
};

struct Published {
  accesskit_unix_adapter *adapter;
  std::map<Id, std::string> sent;      // signature of each node on the other side
  std::map<Id, std::vector<Run> > runs; // text runs of each text node
  std::map<Id, Target> targets;
  Id focus;
  int focused;
  unsigned generation;
  Published() : adapter(0), focus(0), focused(-1), generation(0) {}
};

typedef std::map<Fl_Window*, Published*> Windows;
Windows windows;

// Shared with the thread of AccessKit
std::atomic<bool> listening(false);
std::atomic<unsigned> generation(1); // changes when everything must be sent again
struct Request {
  Fl_Window *window;
  accesskit_action action;
  Id target;
  std::string text;
  double number;
  bool has_number, has_selection;
  accesskit_text_selection selection;
};
std::mutex request_mutex;
std::vector<Request> requests;
int wake_pipe[2] = { -1, -1 };

std::string announcement;
unsigned announcement_count = 0;

void wake() {
  char c = 0;
  if (wake_pipe[1] >= 0 && write(wake_pipe[1], &c, 1) < 0) {
    // the pipe is full: the loop is going to wake anyway
  }
}

////////////////////////////////////////////////////////////////
// ids

struct Key {
  const void *owner;
  int kind;
  long a, b;
  bool operator<(const Key &o) const {
    if (owner != o.owner) return owner < o.owner;
    if (kind != o.kind) return kind < o.kind;
    if (a != o.a) return a < o.a;
    return b < o.b;
  }
};
std::map<Key, Id> ids;
Id next_id = 1;

Id id_of(const void *owner, int kind = WIDGET, long a = 0, long b = 0) {
  Key k = { owner, kind, a, b };
  Id &id = ids[k];
  if (!id) id = next_id++;
  return id;
}

////////////////////////////////////////////////////////////////
// strings

// valid UTF-8 without NUL, as AccessKit needs it
std::string utf8(const char *s, int length = -1) {
  std::string out;
  if (!s) return out;
  if (length < 0) length = (int)strlen(s);
  const char *p = s, *end = s + length;
  while (p < end) {
    int len = 1;
    unsigned u = fl_utf8decode(p, end, &len);
    if (len < 1) len = 1;
    char buf[8];
    int n = fl_utf8encode(u ? u : ' ', buf);
    out.append(buf, n);
    p += len;
  }
  return out;
}

// the label without '&' shortcut marks and without "@symbol" labels
std::string plain_text(const char *text) {
  std::string out;
  if (!text || (text[0] == '@' && text[1] != '@')) return out;
  for (const char *p = text; *p; p++) {
    if ((*p == '&' || *p == '@') && p[1]) p++;
    out += *p;
  }
  return utf8(out.c_str(), (int)out.size());
}

std::string shortcut_text(int shortcut) {
  return shortcut ? utf8(fl_shortcut_label(shortcut)) : std::string();
}

////////////////////////////////////////////////////////////////
// building

// offsets of a widget inside the top-level window
struct Offset { int x, y; };

Node &new_node(Tree &tree, Published &pub, Id id, accesskit_role role, const Target &t) {
  tree.nodes.push_back(Node());
  Node &n = tree.nodes.back();
  n.id = id;
  n.role = role;
  pub.targets[id] = t;
  return n;
}

Target target(Kind kind, Fl_Widget *w, int index = 0, int sub = 0, void *item = 0) {
  Target t = { kind, w, item, index, sub };
  return t;
}

void set_bounds(Node &n, const Fl_Widget *w, const Offset &o) {
  n.x = w->x() + o.x; n.y = w->y() + o.y; n.w = w->w(); n.h = w->h();
}

// Splits a text into runs of one line at most and records the selection.
// text is the whole value; base is the offset of text[0] in the widget.
void add_text(Tree &tree, Published &pub, size_t node_index, Fl_Widget *w,
              const std::string &text, int base, int anchor, int focus) {
  Id owner = tree.nodes[node_index].id;
  std::vector<Run> &runs = pub.runs[owner];
  runs.clear();
  std::vector<Node> made;
  size_t pos = 0;
  int number = 0;
  bool continued = false;
  do {
    Node n;
    n.id = id_of(w, TEXT_RUN, number++);
    n.role = ACCESSKIT_ROLE_TEXT_RUN;
    size_t start = pos;
    int chars = 0;
    bool in_word = false, newline = false;
    while (pos < text.size() && chars < MAX_RUN && !newline) {
      unsigned char c = text[pos];
      int len = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
      if (pos + len > text.size()) len = (int)(text.size() - pos);
      bool word = c >= 0x80 || isalnum(c);
      if (word && !in_word) n.words.push_back((uint8_t)chars);
      in_word = word;
      newline = c == '\n';
      n.lengths.push_back((uint8_t)len);
      pos += len;
      chars++;
    }
    n.has_value = true;
    n.value = text.substr(start, pos - start);
    if (continued) {
      n.previous = made.back().id;
      made.back().next = n.id;
    }
    continued = !newline && pos < text.size();
    Run r = { n.id, base + (int)start, base + (int)pos };
    runs.push_back(r);
    made.push_back(n);
    pub.targets[n.id] = target(TEXT_RUN, w);
    // an empty line after the last newline still holds the cursor
    if (pos >= text.size() && newline) {
      Node last;
      last.id = id_of(w, TEXT_RUN, number++);
      last.role = ACCESSKIT_ROLE_TEXT_RUN;
      last.has_value = true;
      Run e = { last.id, base + (int)pos, base + (int)pos };
      runs.push_back(e);
      made.push_back(last);
    }
  } while (pos < text.size());

  // byte offsets to run and character
  Node &node = tree.nodes[node_index];
  int limit = base + (int)text.size();
  int offsets[2] = { anchor, focus };
  Id run_id[2];
  int run_char[2];
  for (int k = 0; k < 2; k++) {
    int at = offsets[k] < base ? base : offsets[k] > limit ? limit : offsets[k];
    size_t i = 0;
    while (i + 1 < runs.size() && at >= runs[i + 1].start) i++;
    int chars = 0, byte = runs[i].start;
    while (byte < at && chars < (int)made[i].lengths.size()) byte += made[i].lengths[chars++];
    run_id[k] = runs[i].id;
    run_char[k] = chars;
  }
  node.has_selection = anchor >= 0;
  node.anchor_run = run_id[0]; node.anchor_char = run_char[0];
  node.focus_run = run_id[1]; node.focus_char = run_char[1];
  for (size_t i = 0; i < made.size(); i++) node.children.push_back(made[i].id);
  tree.nodes.insert(tree.nodes.end(), made.begin(), made.end());
}

void add_input(Tree &tree, Published &pub, size_t at, Fl_Input_ *in) {
  Node &n = tree.nodes[at];
  int type = in->input_type();
  bool secret = type == FL_SECRET_INPUT;
  n.multiline = type == FL_MULTILINE_INPUT;
  n.role = secret ? ACCESSKIT_ROLE_PASSWORD_INPUT :
           n.multiline ? ACCESSKIT_ROLE_MULTILINE_TEXT_INPUT : ACCESSKIT_ROLE_TEXT_INPUT;
  if (type == FL_INT_INPUT || type == FL_FLOAT_INPUT) n.role = ACCESSKIT_ROLE_NUMBER_INPUT;
  n.read_only = in->readonly() != 0;
  n.can(ACCESSKIT_ACTION_SET_TEXT_SELECTION);
  if (!n.read_only) {
    n.can(ACCESSKIT_ACTION_SET_VALUE);
    n.can(ACCESSKIT_ACTION_REPLACE_SELECTED_TEXT);
  }
  std::string text = utf8(in->value(), in->size());
  int anchor = in->mark(), focus = in->insert_position();
  if (secret) { // only the number of characters is told
    std::string dots;
    int a = 0, f = 0;
    for (size_t i = 0; i < text.size(); i++) {
      if ((text[i] & 0xc0) == 0x80) continue;
      dots += '*';
      if ((int)i < anchor) a++;
      if ((int)i < focus) f++;
    }
    text = dots; anchor = a; focus = f;
  }
  n.has_value = true;
  n.value = text;
  add_text(tree, pub, at, in, text, 0, anchor, focus);
}

void add_text_display(Tree &tree, Published &pub, size_t at, Fl_Text_Display *d) {
  Node &n = tree.nodes[at];
  bool editor = dynamic_cast<Fl_Text_Editor*>(d) != 0;
  n.role = ACCESSKIT_ROLE_MULTILINE_TEXT_INPUT;
  n.read_only = !editor;
  n.can(ACCESSKIT_ACTION_SET_TEXT_SELECTION);
  if (editor) {
    n.can(ACCESSKIT_ACTION_SET_VALUE);
    n.can(ACCESSKIT_ACTION_REPLACE_SELECTED_TEXT);
  }
  Fl_Text_Buffer *buf = d->buffer();
  if (!buf) return;
  int cursor = d->insert_position();
  int start = buf->rewind_lines(cursor, MAX_TEXT_LINES / 2);
  int end = buf->line_end(buf->skip_lines(cursor, MAX_TEXT_LINES / 2));
  if (end < buf->length()) end++; // the newline
  char *range = buf->text_range(start, end);
  std::string text = utf8(range);
  free(range);
  int anchor = cursor, sel_start, sel_end;
  if (buf->selection_position(&sel_start, &sel_end) && sel_start != sel_end)
    anchor = cursor == sel_start ? sel_end : sel_start;
  add_text(tree, pub, at, d, text, start, anchor, cursor);
}

// the text of an HTML page, one line for each block
std::string html_text(const char *html) {
  std::string out;
  if (!html) return out;
  bool space = false;
  for (const char *p = html; *p; p++) {
    if (*p == '<') {
      const char *end = strchr(p, '>');
      if (!end) break;
      const char *t = p + 1;
      if (*t == '/') t++;
      std::string tag;
      while (isalnum((unsigned char)*t)) tag += (char)tolower((unsigned char)*t++);
      if (tag == "br" || tag == "p" || tag == "div" || tag == "li" || tag == "tr" ||
          tag == "ul" || tag == "ol" || tag == "table" || tag == "pre" || tag == "hr" ||
          (tag.size() == 2 && tag[0] == 'h')) {
        if (!out.empty() && out[out.size() - 1] != '\n') out += '\n';
      }
      if (tag == "title" || tag == "style" || tag == "script") {
        std::string close = "</" + tag;
        const char *q = end;
        while (*q && fl_utf_strncasecmp(q, close.c_str(), (int)close.size())) q++;
        if (!*q) break;
        end = strchr(q, '>');
        if (!end) break;
      }
      p = end;
      space = false;
    } else if (*p == '&') {
      static const char *names[] = { "lt;", "gt;", "amp;", "quot;", "nbsp;" };
      static const char values[] = "<>&\" ";
      if (space) out += ' ';
      int i = 0;
      while (i < 5 && strncmp(p + 1, names[i], strlen(names[i]))) i++;
      if (i < 5) { out += values[i]; p += strlen(names[i]); }
      else out += '&';
      space = false;
    } else if (isspace((unsigned char)*p)) {
      space = !out.empty() && out[out.size() - 1] != '\n';
    } else {
      if (space) out += ' ';
      space = false;
      out += *p;
    }
  }
  return utf8(out.c_str(), (int)out.size());
}

// the first item and the end of the part of a long list that is published
void window_of(int current, int total, int &from, int &to) {
  from = current - MAX_ITEMS / 2;
  if (from > total - MAX_ITEMS) from = total - MAX_ITEMS;
  if (from < 0) from = 0;
  to = from + MAX_ITEMS;
  if (to > total) to = total;
}

// text of a browser line without its "@" format codes, columns joined
std::string browser_line(Fl_Browser *b, const char *t) {
  std::string out;
  if (!t) return out;
  char fc = b->format_char(), cc = b->column_char();
  while (*t) {
    while (fc && t[0] == fc && t[1] && t[1] != fc) {
      t++;
      char code = *t++;
      if (code == '.') break;                       // end of the codes
      if (code == 'B' || code == 'C' || code == 'F' || code == 'S')
        while (isdigit((unsigned char)*t)) t++;     // with a number
    }
    if (fc && t[0] == fc && t[1] == fc) t++;
    while (*t && *t != cc) out += *t++;
    if (*t) { out += ", "; t++; }
  }
  return utf8(out.c_str(), (int)out.size());
}

// Adds an item of a list: the current one gets the focus of its list
void add_item(Tree &tree, Published &pub, size_t list, Fl_Widget *w, accesskit_role role,
              const std::string &text, int line, int total, int selected, bool current) {
  Node n;
  n.id = id_of(w, ITEM, line);
  n.role = role;
  n.label = text;
  n.selected = selected;
  n.position = line;
  n.size = total;
  n.can(ACCESSKIT_ACTION_CLICK);
  n.can(ACCESSKIT_ACTION_FOCUS);
  pub.targets[n.id] = target(ITEM, w, line);
  tree.nodes[list].children.push_back(n.id);
  if (current && Fl::focus() == w) tree.focus = n.id;
  tree.nodes.push_back(n);
}

void add_browser(Tree &tree, Published &pub, size_t at, Fl_Browser *b) {
  tree.nodes[at].role = ACCESSKIT_ROLE_LIST_BOX;
  int current = b->value(), from, to;
  window_of(current - 1, b->size(), from, to);
  for (int line = from + 1; line <= to; line++) {
    if (!b->visible(line)) continue;
    add_item(tree, pub, at, b, ACCESSKIT_ROLE_LIST_BOX_OPTION, browser_line(b, b->text(line)),
             line, b->size(), b->selected(line) != 0, line == current);
  }
}

void add_check_browser(Tree &tree, Published &pub, size_t at, Fl_Check_Browser *b) {
  tree.nodes[at].role = ACCESSKIT_ROLE_LIST_BOX;
  int current = b->value(), from, to;
  window_of(current - 1, b->nitems(), from, to);
  for (int line = from + 1; line <= to; line++) {
    const char *text = b->text(line);
    add_item(tree, pub, at, b, ACCESSKIT_ROLE_LIST_BOX_OPTION, utf8(text), line, b->nitems(),
             line == current, line == current);
    tree.nodes.back().toggled = b->checked(line) != 0;
  }
}

void add_tree_item(Tree &tree, Published &pub, size_t parent, Fl_Tree *t, Fl_Tree_Item *item,
                   int level, int &count) {
  if (!item || !item->visible() || count >= MAX_ITEMS * 4) return;
  count++;
  Id id = id_of(item, ITEM);
  tree.nodes[parent].children.push_back(id);
  size_t at = tree.nodes.size();
  Node &n = new_node(tree, pub, id, ACCESSKIT_ROLE_TREE_ITEM, target(ITEM, t, 0, 0, item));
  n.label = utf8(item->label());
  n.level = level;
  n.selected = item->is_selected() != 0;
  n.disabled = !item->is_active();
  n.can(ACCESSKIT_ACTION_CLICK);
  n.can(ACCESSKIT_ACTION_FOCUS);
  if (item->has_children()) {
    n.expanded = item->is_open() != 0;
    n.can(item->is_open() ? ACCESSKIT_ACTION_COLLAPSE : ACCESSKIT_ACTION_EXPAND);
  }
  if (t->get_item_focus() == item && Fl::focus() == t) tree.focus = id;
  if (item->is_open())
    for (int i = 0; i < item->children(); i++)
      add_tree_item(tree, pub, at, t, item->child(i), level + 1, count);
}

void add_table(Tree &tree, Published &pub, size_t at, Fl_Table *t) {
  tree.nodes[at].role = ACCESSKIT_ROLE_TABLE;
  tree.nodes[at].rows = t->rows();
  tree.nodes[at].cols = t->cols();
  Extra *e = extra_of(t, false);
  if (!e || !e->cell || t->rows() < 1 || t->cols() < 1) return;
  int r1, r2, c1, c2, sr1, sc1, sr2, sc2;
  t->visible_cells(r1, r2, c1, c2);
  t->get_selection(sr1, sc1, sr2, sc2);
  if (r1 < 0 || c1 < 0 || r2 >= t->rows() || c2 >= t->cols()) return;
  for (int r = r1; r <= r2; r++) {
    Id row_id = id_of(t, ITEM, -1, r);
    size_t row_at = tree.nodes.size();
    tree.nodes[at].children.push_back(row_id);
    Node &row = new_node(tree, pub, row_id, ACCESSKIT_ROLE_ROW, target(WIDGET, t));
    row.row = r;
    for (int c = c1; c <= c2; c++) {
      Id id = id_of(t, ITEM, c, r);
      tree.nodes[row_at].children.push_back(id);
      Node &n = new_node(tree, pub, id, ACCESSKIT_ROLE_CELL, target(ITEM, t, r, c));
      n.label = utf8(e->cell(t, r, c));
      n.row = r;
      n.col = c;
      n.selected = t->is_selected(r, c) != 0;
      n.can(ACCESSKIT_ACTION_CLICK);
      n.can(ACCESSKIT_ACTION_FOCUS);
      if (Fl::focus() == t && r == sr1 && c == sc1) tree.focus = id;
    }
  }
}

// x position of the items of a menu bar, as Fl_Menu_Bar draws them
int bar_item_x(Fl_Menu_ *bar, int index, int &width) {
  int x = 6, i = 0;
  fl_font(bar->textfont(), bar->textsize());
  for (const Fl_Menu_Item *m = bar->menu(); m && m->text; m = m->next(), i++) {
    width = m->measure(0, bar) + 16;
    if (i == index) break;
    x += width;
  }
  return x;
}

void add_menu_bar(Tree &tree, Published &pub, size_t at, Fl_Menu_Bar *bar, const Offset &o) {
  tree.nodes[at].role = ACCESSKIT_ROLE_MENU_BAR;
  int i = 0;
  for (const Fl_Menu_Item *m = bar->menu(); m && m->text; m = m->next(), i++) {
    Id id = id_of(bar, BAR_ITEM, i);
    tree.nodes[at].children.push_back(id);
    Node &n = new_node(tree, pub, id, ACCESSKIT_ROLE_MENU_ITEM, target(BAR_ITEM, bar, i));
    n.label = plain_text(m->text);
    n.shortcut = shortcut_text(m->shortcut_);
    n.disabled = !m->active();
    n.can(ACCESSKIT_ACTION_CLICK);
    int width = 0;
    n.x = bar->x() + o.x + bar_item_x(bar, i, width);
    n.y = bar->y() + o.y; n.w = width; n.h = bar->h();
  }
}

void add_widget(Tree &tree, Published &pub, Fl_Widget *w, size_t parent, Offset o);

void add_tabs(Tree &tree, Published &pub, size_t at, Fl_Tabs *tabs, const Offset &o) {
  Fl_Widget *shown = tabs->value();
  Id list = id_of(tabs, ITEM, -1);
  tree.nodes[at].children.push_back(list);
  size_t list_at = tree.nodes.size();
  Node &l = new_node(tree, pub, list, ACCESSKIT_ROLE_TAB_LIST, target(WIDGET, tabs));
  set_bounds(l, tabs, o);
  for (int i = 0; i < tabs->children(); i++) {
    Fl_Widget *c = tabs->child(i);
    Id id = id_of(tabs, ITEM, i);
    tree.nodes[list_at].children.push_back(id);
    Node &n = new_node(tree, pub, id, ACCESSKIT_ROLE_TAB, target(ITEM, tabs, i));
    n.label = plain_text(c->label());
    n.selected = c == shown;
    n.position = i + 1;
    n.size = tabs->children();
    n.disabled = !c->active();
    n.can(ACCESSKIT_ACTION_CLICK);
    n.can(ACCESSKIT_ACTION_FOCUS);
    if (c == shown && Fl::focus() == tabs) tree.focus = id;
  }
  if (shown) add_widget(tree, pub, shown, at, o);
}

void add_valuator(Node &n, Fl_Valuator *v) {
  n.has_numeric = true;
  n.numeric = v->value();
  n.min = v->minimum() < v->maximum() ? v->minimum() : v->maximum();
  n.max = v->minimum() < v->maximum() ? v->maximum() : v->minimum();
  n.step = v->step();
  char text[128];
  v->format(text);
  n.has_value = true;
  n.value = utf8(text);
  n.can(ACCESSKIT_ACTION_INCREMENT);
  n.can(ACCESSKIT_ACTION_DECREMENT);
  n.can(ACCESSKIT_ACTION_SET_VALUE);
}

void add_widget(Tree &tree, Published &pub, Fl_Widget *w, size_t parent, Offset o) {
  if (!w->visible()) return;
  Fl_Window *win = w->as_window();
  if (win && (win->menu_window() || win->tooltip_window())) return;
  Fl_Group *group = w->as_group();
  Extra *extra = extra_of(w, false);

  Id id = id_of(w);
  size_t at = tree.nodes.size();
  tree.nodes[parent].children.push_back(id);
  new_node(tree, pub, id, ACCESSKIT_ROLE_GENERIC_CONTAINER, target(WIDGET, w));
  if (Fl::focus() == w) tree.focus = id;
  {
    Node &n = tree.nodes[at];
    set_bounds(n, w, o);
    n.label = plain_text(w->label());
    const char *tip = w->tooltip();
    // a tooltip inherited from the parent group says nothing about this widget
    if (tip && w->parent() && tip == w->parent()->tooltip()) tip = 0;
    if (tip && *tip) {
      if (n.label.empty()) n.label = utf8(tip);
      else n.description = utf8(tip);
    }
    if (extra && !extra->name.empty()) n.label = utf8(extra->name.c_str());
    if (extra && !extra->description.empty()) n.description = utf8(extra->description.c_str());
    n.disabled = !w->active_r();
    if (w->visible_focus() && (dynamic_cast<Fl_Button*>(w) || dynamic_cast<Fl_Input_*>(w) ||
        dynamic_cast<Fl_Valuator*>(w) || dynamic_cast<Fl_Menu_*>(w) ||
        dynamic_cast<Fl_Text_Display*>(w) || dynamic_cast<Fl_Browser*>(w)))
      n.can(ACCESSKIT_ACTION_FOCUS);
  }
  if (win) { o.x += win->x(); o.y += win->y(); } // a subwindow

  if (Fl_Button *b = dynamic_cast<Fl_Button*>(w)) {
    Node &n = tree.nodes[at];
    n.role = dynamic_cast<Fl_Return_Button*>(w) ? ACCESSKIT_ROLE_DEFAULT_BUTTON
                                                : ACCESSKIT_ROLE_BUTTON;
    // Fl_Check_Button, Fl_Round_Button and Fl_Light_Button show a state
    if (dynamic_cast<Fl_Light_Button*>(w)) {
      n.role = b->type() == FL_RADIO_BUTTON ? ACCESSKIT_ROLE_RADIO_BUTTON
                                            : ACCESSKIT_ROLE_CHECK_BOX;
      n.toggled = b->value() != 0;
    } else if (b->type() == FL_TOGGLE_BUTTON || b->type() == FL_RADIO_BUTTON) {
      n.toggled = b->value() != 0;
    }
    n.shortcut = shortcut_text(b->shortcut());
    n.can(ACCESSKIT_ACTION_CLICK);
  } else if (Fl_Input_ *in = dynamic_cast<Fl_Input_*>(w)) {
    add_input(tree, pub, at, in);
  } else if (Fl_Value_Input *vi = dynamic_cast<Fl_Value_Input*>(w)) {
    tree.nodes[at].role = ACCESSKIT_ROLE_SPIN_BUTTON;
    add_valuator(tree.nodes[at], vi);
    if (Fl::focus() == &vi->input) tree.focus = id;
  } else if (Fl_Valuator *v = dynamic_cast<Fl_Valuator*>(w)) {
    Node &n = tree.nodes[at];
    n.role = dynamic_cast<Fl_Scrollbar*>(w) ? ACCESSKIT_ROLE_SCROLL_BAR :
             dynamic_cast<Fl_Slider*>(w) ? ACCESSKIT_ROLE_SLIDER :
             ACCESSKIT_ROLE_SPIN_BUTTON;
    add_valuator(n, v);
    if (dynamic_cast<Fl_Value_Output*>(w)) {
      n.role = ACCESSKIT_ROLE_STATUS;
      n.actions = 0;
    }
  } else if (Fl_Spinner *s = dynamic_cast<Fl_Spinner*>(w)) {
    Node &n = tree.nodes[at];
    n.role = ACCESSKIT_ROLE_SPIN_BUTTON;
    n.has_numeric = true;
    n.numeric = s->value();
    n.min = s->minimum(); n.max = s->maximum(); n.step = s->step();
    char text[64];
    snprintf(text, sizeof(text), "%g", s->value());
    n.has_value = true;
    n.value = text;
    n.can(ACCESSKIT_ACTION_INCREMENT);
    n.can(ACCESSKIT_ACTION_DECREMENT);
    n.can(ACCESSKIT_ACTION_SET_VALUE);
    n.can(ACCESSKIT_ACTION_FOCUS);
    for (Fl_Widget *f = Fl::focus(); f; f = f->parent())
      if (f == w) tree.focus = id;
  } else if (Fl_Progress *p = dynamic_cast<Fl_Progress*>(w)) {
    Node &n = tree.nodes[at];
    n.role = ACCESSKIT_ROLE_PROGRESS_INDICATOR;
    n.has_numeric = true;
    n.numeric = p->value(); n.min = p->minimum(); n.max = p->maximum();
  } else if (Fl_Menu_Bar *bar = dynamic_cast<Fl_Menu_Bar*>(w)) {
    add_menu_bar(tree, pub, at, bar, o);
  } else if (Fl_Menu_ *m = dynamic_cast<Fl_Menu_*>(w)) {
    Node &n = tree.nodes[at];
    if (dynamic_cast<Fl_Choice*>(w)) {
      n.role = ACCESSKIT_ROLE_COMBO_BOX;
      const Fl_Menu_Item *item = m->mvalue();
      n.has_value = true;
      n.value = item ? plain_text(item->text) : std::string();
      // AT-SPI has no value for a combo box: the choice is also described
      if (n.description.empty()) n.description = n.value;
      n.expanded = 0;
    } else {
      n.role = ACCESSKIT_ROLE_BUTTON;
      n.expanded = 0;
    }
    n.can(ACCESSKIT_ACTION_CLICK);
    n.can(ACCESSKIT_ACTION_EXPAND);
  } else if (Fl_Browser *br = dynamic_cast<Fl_Browser*>(w)) {
    add_browser(tree, pub, at, br);
  } else if (Fl_Check_Browser *cb = dynamic_cast<Fl_Check_Browser*>(w)) {
    add_check_browser(tree, pub, at, cb);
  } else if (Fl_Text_Display *td = dynamic_cast<Fl_Text_Display*>(w)) {
    // Fl_Terminal keeps its text in its own ring buffer
    add_text_display(tree, pub, at, td);
  } else if (Fl_Terminal *term = dynamic_cast<Fl_Terminal*>(w)) {
    tree.nodes[at].role = ACCESSKIT_ROLE_TERMINAL;
    tree.nodes[at].read_only = true;
    const char *all = term->text();
    std::string text = utf8(all);
    free((void*)all);
    size_t cut = text.size(), lines = 0;
    while (cut > 0 && lines < (size_t)MAX_TEXT_LINES)
      if (text[--cut] == '\n') lines++;
    if (cut) text.erase(0, cut + 1);
    add_text(tree, pub, at, term, text, 0, (int)text.size(), (int)text.size());
  } else if (Fl_Help_View *hv = dynamic_cast<Fl_Help_View*>(w)) {
    Node &n = tree.nodes[at];
    n.role = ACCESSKIT_ROLE_DOCUMENT;
    n.read_only = true;
    std::string text = html_text(hv->value());
    add_text(tree, pub, at, hv, text, 0, 0, 0);
  } else if (Fl_Tree *t = dynamic_cast<Fl_Tree*>(w)) {
    tree.nodes[at].role = ACCESSKIT_ROLE_TREE;
    int count = 0;
    if (t->root() && t->showroot()) {
      add_tree_item(tree, pub, at, t, t->root(), 1, count);
    } else if (t->root()) {
      for (int i = 0; i < t->root()->children(); i++)
        add_tree_item(tree, pub, at, t, t->root()->child(i), 1, count);
    }
  } else if (Fl_Table *table = dynamic_cast<Fl_Table*>(w)) {
    add_table(tree, pub, at, table);
    // widgets put in the cells
    for (int i = 0; i < table->children(); i++)
      add_widget(tree, pub, table->child(i), at, o);
  } else if (Fl_Tabs *tabs = dynamic_cast<Fl_Tabs*>(w)) {
    add_tabs(tree, pub, at, tabs, o);
  } else if (group) {
    Node &n = tree.nodes[at];
    n.role = dynamic_cast<Fl_Scroll*>(w) ? ACCESSKIT_ROLE_SCROLL_VIEW :
             n.label.empty() ? ACCESSKIT_ROLE_GENERIC_CONTAINER : ACCESSKIT_ROLE_GROUP;
    for (int i = 0; i < group->children(); i++)
      add_widget(tree, pub, group->child(i), at, o);
  } else {
    // a box, or a widget of the program that FLTK knows nothing about
    Node &n = tree.nodes[at];
    if (!n.label.empty()) {
      n.role = w->image() && !w->label() ? ACCESSKIT_ROLE_IMAGE : ACCESSKIT_ROLE_LABEL;
      if (Fl::focus() == w) n.role = ACCESSKIT_ROLE_BUTTON;
      if (n.role == ACCESSKIT_ROLE_LABEL) { // the text of a label is its value
        n.has_value = true;
        n.value = n.label;
        n.label.clear();
      }
    }
  }
}

////////////////////////////////////////////////////////////////
// the open menus

void add_menus(Tree &tree, Published &pub) {
  Fl_Accessible_Menu menus[20];
  int count = fl_accessible_menus(menus, 20);
  size_t parent = 0;
  for (int level = 0; level < count; level++) {
    if (menus[level].is_bar || !menus[level].items) continue;
    const Fl_Menu_Item *items = menus[level].items;
    Id menu = id_of(items, MENU_ITEM, -1, level);
    tree.nodes[parent].children.push_back(menu);
    size_t at = tree.nodes.size();
    new_node(tree, pub, menu, ACCESSKIT_ROLE_MENU, target(MENU_ITEM, 0, -1, level));
    tree.focus = menu;
    int total = 0;
    for (const Fl_Menu_Item *m = items->first(); m && m->text; m = m->next()) total++;
    int i = 0, from, to;
    window_of(menus[level].selected, total, from, to);
    // Fl_Menu_Item::next() counts from the first visible item, as the menu does
    for (const Fl_Menu_Item *m = items->first(); m && m->text; m = m->next(), i++) {
      if (i < from || i >= to) continue;
      Id id = id_of(m, MENU_ITEM, i, level);
      tree.nodes[at].children.push_back(id);
      accesskit_role role = m->radio() ? ACCESSKIT_ROLE_MENU_ITEM_RADIO :
                            m->checkbox() ? ACCESSKIT_ROLE_MENU_ITEM_CHECK_BOX :
                            ACCESSKIT_ROLE_MENU_ITEM;
      Node &n = new_node(tree, pub, id, role, target(MENU_ITEM, 0, i, level));
      n.label = plain_text(m->text);
      n.shortcut = shortcut_text(m->shortcut_);
      n.disabled = !m->active();
      n.position = i + 1;
      n.size = total;
      if (m->radio() || m->checkbox()) n.toggled = m->value() != 0;
      if (m->submenu()) n.expanded = level + 1 < count && menus[level].selected == i;
      n.can(ACCESSKIT_ACTION_CLICK);
      n.can(ACCESSKIT_ACTION_FOCUS);
      if (menus[level].selected == i) tree.focus = id;
    }
  }
}

// Items and menus have no rectangle of their own in the public API: they take
// that of what contains them, so that every node can be reached through the
// component interface of AT-SPI. Parents come before their children.
void inherit_bounds(Tree &tree) {
  std::map<Id, size_t> index;
  for (size_t i = 0; i < tree.nodes.size(); i++) index[tree.nodes[i].id] = i;
  for (size_t i = 0; i < tree.nodes.size(); i++) {
    const Node &n = tree.nodes[i];
    for (size_t c = 0; c < n.children.size(); c++) {
      std::map<Id, size_t>::iterator it = index.find(n.children[c]);
      if (it == index.end()) continue;
      Node &child = tree.nodes[it->second];
      if (child.role == ACCESSKIT_ROLE_TEXT_RUN || (child.w > 0 && child.h > 0)) continue;
      child.x = n.x; child.y = n.y; child.w = n.w; child.h = n.h;
    }
  }
}

////////////////////////////////////////////////////////////////
// publishing

// the window that shows the open menus: the one that had the focus last
Fl_Window *menu_owner = 0;

void build(Fl_Window *win, Published &pub, Tree &tree) {
  pub.targets.clear();
  pub.runs.clear();
  tree.nodes.clear();
  Id root = id_of(win);
  new_node(tree, pub, root,
           win->modal() ? ACCESSKIT_ROLE_DIALOG : ACCESSKIT_ROLE_WINDOW, target(WIDGET, win));
  tree.focus = root;
  {
    Node &n = tree.nodes[0];
    n.label = utf8(win->label());
    Extra *e = extra_of(win, false);
    if (e && !e->name.empty()) n.label = utf8(e->name.c_str());
    n.modal = win->modal() != 0;
    n.w = win->w(); n.h = win->h();
  }
  Offset o = { 0, 0 };
  for (int i = 0; i < win->children(); i++)
    add_widget(tree, pub, win->child(i), 0, o);
  if (win == menu_owner) {
    add_menus(tree, pub);
    if (announcement_count) {
      Id id = id_of(0, ANNOUNCEMENT, announcement_count);
      tree.nodes[0].children.push_back(id);
      Node &n = new_node(tree, pub, id, ACCESSKIT_ROLE_STATUS, target(ANNOUNCEMENT, 0));
      n.label = announcement;
      n.has_value = true;
      n.value = announcement;
      n.live = true;
    }
  }
  inherit_bounds(tree);
}

struct Update {
  Tree *tree;
  Published *pub;
};

// called by AccessKit, in this thread, when somebody is listening
accesskit_tree_update *make_update(void *data) {
  Update *u = (Update*)data;
  Tree &tree = *u->tree;
  Published &pub = *u->pub;
  bool full = pub.generation != generation.load();
  if (full) {
    pub.generation = generation.load();
    pub.sent.clear();
  }
  accesskit_tree_update *update =
    accesskit_tree_update_with_capacity_and_focus(full ? tree.nodes.size() : 8, tree.focus);
  std::map<Id, std::string> sent;
  for (size_t i = 0; i < tree.nodes.size(); i++) {
    const Node &n = tree.nodes[i];
    std::string s = n.signature();
    std::map<Id, std::string>::iterator it = pub.sent.find(n.id);
    if (it == pub.sent.end() || it->second != s)
      accesskit_tree_update_push_node(update, n.id, n.make());
    sent[n.id].swap(s);
  }
  pub.sent.swap(sent);
  if (full) {
    accesskit_tree_info *info = accesskit_tree_info_new(tree.nodes[0].id);
    accesskit_tree_info_set_toolkit_name(info, "FLTK");
    accesskit_tree_update_set_tree_info(update, info);
  }
  return update;
}

bool changed(const Tree &tree, const Published &pub) {
  if (pub.generation != generation.load() || tree.focus != pub.focus ||
      tree.nodes.size() != pub.sent.size())
    return true;
  for (size_t i = 0; i < tree.nodes.size(); i++) {
    std::map<Id, std::string>::const_iterator it = pub.sent.find(tree.nodes[i].id);
    if (it == pub.sent.end() || it->second != tree.nodes[i].signature()) return true;
  }
  return false;
}

// AccessKit handlers, in its own thread

accesskit_tree_update *activation_cb(void *) {
  listening.store(true);
  generation++;
  wake();
  return 0; // the tree comes from the FLTK thread
}

void action_cb(accesskit_action_request *request, void *window) {
  Request r;
  r.window = (Fl_Window*)window;
  r.action = request->action;
  r.target = request->target_node;
  r.number = 0;
  r.has_number = r.has_selection = false;
  if (request->data.has_value) {
    const accesskit_action_data &d = request->data.value;
    if (d.tag == ACCESSKIT_ACTION_DATA_VALUE && d.value) r.text = d.value;
    if (d.tag == ACCESSKIT_ACTION_DATA_NUMERIC_VALUE) {
      r.number = d.numeric_value;
      r.has_number = true;
    }
    if (d.tag == ACCESSKIT_ACTION_DATA_SET_TEXT_SELECTION) {
      r.selection = d.set_text_selection;
      r.has_selection = true;
    }
  }
  accesskit_action_request_free(request);
  {
    std::lock_guard<std::mutex> lock(request_mutex);
    requests.push_back(r);
  }
  wake();
}

void deactivation_cb(void *) {
  listening.store(false);
  generation++;
  wake();
}

// adapters follow the windows that are shown
void follow_windows() {
  Windows shown;
  Fl_Window *first = 0;
  for (Fl_Window *win = Fl::first_window(); win; win = Fl::next_window(win)) {
    // subwindows are part of their parent
    if (win->parent() || win->menu_window() || win->tooltip_window() || !win->visible())
      continue;
    Windows::iterator it = windows.find(win);
    if (it != windows.end()) {
      shown.insert(*it);
      windows.erase(it);
    } else {
      Published *pub = new Published;
      pub->adapter = accesskit_unix_adapter_new(activation_cb, 0, action_cb, win,
                                                deactivation_cb, 0);
      shown[win] = pub;
    }
    if (!first) first = win;
  }
  // what is left belongs to windows that were hidden or deleted
  for (Windows::iterator it = windows.begin(); it != windows.end(); ++it) {
    accesskit_unix_adapter_free(it->second->adapter);
    delete it->second;
  }
  windows.swap(shown);
  Fl_Widget *f = Fl::focus();
  if (f && f->top_window() && windows.count(f->top_window())) menu_owner = f->top_window();
  else if (!windows.count(menu_owner)) menu_owner = first;
}

void sync() {
  follow_windows();
  if (!listening.load()) return;
  Fl_Accessible_Menu menu;
  bool menu_open = fl_accessible_menus(&menu, 1) > 0;
  for (Windows::iterator it = windows.begin(); it != windows.end(); ++it) {
    Fl_Window *win = it->first;
    Published &pub = *it->second;
    bool focused = (Fl::focus() && Fl::focus()->top_window() == win) ||
                   (menu_open && win == menu_owner);
    if (pub.focused != (int)focused) {
      pub.focused = focused;
      accesskit_unix_adapter_update_window_focus_state(pub.adapter, focused);
    }
    Tree tree;
    build(win, pub, tree);
    if (!changed(tree, pub)) continue;
    pub.focus = tree.focus;
    Update u = { &tree, &pub };
    accesskit_unix_adapter_update_if_active(pub.adapter, make_update, &u);
  }
}

////////////////////////////////////////////////////////////////
// actions

void changed_value(Fl_Widget *w) {
  w->set_changed();
  w->redraw();
  w->do_callback(FL_REASON_CHANGED);
}

// presses a key on a widget, as the user would
void press(Fl_Widget *w, int key) {
  int old_key = Fl::e_keysym, old_state = Fl::e_state;
  Fl::e_keysym = key;
  Fl::e_state = 0;
  w->handle(FL_KEYBOARD);
  Fl::e_keysym = old_key;
  Fl::e_state = old_state;
}

// byte offset of a position given as a text run and a character in it
bool text_offset(Published &pub, Id owner, const accesskit_text_position &pos,
                 const std::string &text, int base, int &offset) {
  std::vector<Run> &runs = pub.runs[owner];
  for (size_t i = 0; i < runs.size(); i++) {
    if (runs[i].id != pos.node) continue;
    int at = runs[i].start;
    for (size_t c = 0; c < pos.character_index && at < runs[i].end; c++) {
      at++;
      while (at < runs[i].end && at - base < (int)text.size() &&
             (text[at - base] & 0xc0) == 0x80) at++;
    }
    offset = at;
    return true;
  }
  return false;
}

void act_input(Fl_Input_ *in, const Request &r, Published &pub) {
  if (r.action == ACCESSKIT_ACTION_SET_TEXT_SELECTION && r.has_selection) {
    std::string text(in->value(), in->size());
    if (in->input_type() == FL_SECRET_INPUT) return;
    int anchor, focus;
    if (text_offset(pub, r.target, r.selection.anchor, text, 0, anchor) &&
        text_offset(pub, r.target, r.selection.focus, text, 0, focus)) {
      in->insert_position(focus, anchor);
      in->redraw();
    }
  } else if (!in->readonly()) {
    if (r.action == ACCESSKIT_ACTION_SET_VALUE) {
      in->value(r.text.c_str());
      changed_value(in);
    } else if (r.action == ACCESSKIT_ACTION_REPLACE_SELECTED_TEXT) {
      int a = in->mark(), b = in->insert_position();
      in->replace(a < b ? a : b, a < b ? b : a, r.text.c_str());
      changed_value(in);
    }
  }
}

void act_text_display(Fl_Text_Display *d, const Request &r, Published &pub) {
  Fl_Text_Buffer *buf = d->buffer();
  if (!buf) return;
  bool editor = dynamic_cast<Fl_Text_Editor*>(d) != 0;
  if (r.action == ACCESSKIT_ACTION_SET_TEXT_SELECTION && r.has_selection) {
    std::vector<Run> &runs = pub.runs[r.target];
    if (runs.empty()) return;
    int base = runs[0].start;
    char *range = buf->text_range(base, runs.back().end);
    std::string text = range;
    free(range);
    int anchor, focus;
    if (text_offset(pub, r.target, r.selection.anchor, text, base, anchor) &&
        text_offset(pub, r.target, r.selection.focus, text, base, focus)) {
      if (anchor != focus) buf->select(anchor < focus ? anchor : focus,
                                       anchor < focus ? focus : anchor);
      else buf->unselect();
      d->insert_position(focus);
      d->show_insert_position();
    }
  } else if (editor && r.action == ACCESSKIT_ACTION_SET_VALUE) {
    buf->text(r.text.c_str());
    changed_value(d);
  } else if (editor && r.action == ACCESSKIT_ACTION_REPLACE_SELECTED_TEXT) {
    int a, b;
    if (!buf->selection_position(&a, &b) || a == b) a = b = d->insert_position();
    buf->replace(a, b, r.text.c_str());
    d->insert_position(a + (int)r.text.size());
    changed_value(d);
  }
}

void act_item(const Target &t, const Request &r) {
  bool click = r.action == ACCESSKIT_ACTION_CLICK;
  bool focus = r.action == ACCESSKIT_ACTION_FOCUS;
  if (Fl_Browser *b = dynamic_cast<Fl_Browser*>(t.widget)) {
    if (!click && !focus) return;
    b->take_focus();
    if (b->type() != FL_MULTI_BROWSER) b->deselect();
    b->select(t.index);
    b->middleline(t.index);
    if (click) changed_value(b);
  } else if (Fl_Check_Browser *cb = dynamic_cast<Fl_Check_Browser*>(t.widget)) {
    if (click) {
      cb->checked(t.index, !cb->checked(t.index));
      changed_value(cb);
    }
  } else if (Fl_Tree *tree = dynamic_cast<Fl_Tree*>(t.widget)) {
    Fl_Tree_Item *item = (Fl_Tree_Item*)t.item;
    if (click || focus) {
      tree->take_focus();
      tree->set_item_focus(item);
      if (click) tree->select_only(item);
    } else if (r.action == ACCESSKIT_ACTION_EXPAND) {
      tree->open(item);
    } else if (r.action == ACCESSKIT_ACTION_COLLAPSE) {
      tree->close(item);
    }
    tree->redraw();
  } else if (Fl_Tabs *tabs = dynamic_cast<Fl_Tabs*>(t.widget)) {
    if ((click || focus) && t.index < tabs->children() &&
        tabs->value(tabs->child(t.index))) changed_value(tabs);
  } else if (Fl_Table *table = dynamic_cast<Fl_Table*>(t.widget)) {
    if (click || focus) {
      table->take_focus();
      table->set_selection(t.index, t.sub, t.index, t.sub);
      table->redraw();
    }
  }
}

void act(const Request &r) {
  Windows::iterator w = windows.find(r.window);
  if (w == windows.end()) return;
  Published &pub = *w->second;
  Tree tree;
  build(w->first, pub, tree); // the targets as they are now
  std::map<Id, Target>::iterator it = pub.targets.find(r.target);
  if (it == pub.targets.end()) return;
  Target t = it->second;

  if (t.kind == MENU_ITEM) {
    if (r.action == ACCESSKIT_ACTION_CLICK || r.action == ACCESSKIT_ACTION_FOCUS)
      fl_accessible_menu_pick(t.sub, t.index, r.action == ACCESSKIT_ACTION_CLICK);
    else if (r.action == ACCESSKIT_ACTION_COLLAPSE)
      fl_accessible_menu_close();
    return;
  }
  Fl_Widget *widget = t.widget;
  if (!widget || !widget->active_r()) return;
  if (t.kind == BAR_ITEM) {
    if (r.action != ACCESSKIT_ACTION_CLICK) return;
    // a click on the title, as the pointer would do it
    Fl_Menu_Bar *bar = (Fl_Menu_Bar*)widget;
    int width = 0, x = bar_item_x(bar, t.index, width);
    Fl::e_x = bar->x() + x + 1;
    Fl::e_y = bar->y() + bar->h() / 2;
    Fl::e_x_root = Fl::e_x + bar->window()->x_root();
    Fl::e_y_root = Fl::e_y + bar->window()->y_root();
    Fl::e_keysym = FL_Button + FL_LEFT_MOUSE;
    bar->handle(FL_PUSH);
    return;
  }
  if (t.kind == ITEM) {
    act_item(t, r);
    return;
  }
  if (t.kind != WIDGET) return;

  Fl_Widget_Tracker alive(widget);
  if (r.action == ACCESSKIT_ACTION_FOCUS) {
    widget->take_focus();
  } else if (Fl_Input_ *in = dynamic_cast<Fl_Input_*>(widget)) {
    act_input(in, r, pub);
  } else if (Fl_Text_Display *td = dynamic_cast<Fl_Text_Display*>(widget)) {
    act_text_display(td, r, pub);
  } else if (Fl_Menu_ *m = dynamic_cast<Fl_Menu_*>(widget)) {
    if (r.action == ACCESSKIT_ACTION_CLICK || r.action == ACCESSKIT_ACTION_EXPAND) {
      m->take_focus();
      if (alive.exists()) press(m, ' ');
    }
  } else if (Fl_Button *b = dynamic_cast<Fl_Button*>(widget)) {
    if (r.action != ACCESSKIT_ACTION_CLICK) return;
    Fl::focus(b);
    if (alive.exists()) press(b, ' ');
  } else if (Fl_Spinner *s = dynamic_cast<Fl_Spinner*>(widget)) {
    double v = s->value();
    if (r.action == ACCESSKIT_ACTION_INCREMENT) v += s->step();
    else if (r.action == ACCESSKIT_ACTION_DECREMENT) v -= s->step();
    else if (r.action == ACCESSKIT_ACTION_SET_VALUE)
      v = r.has_number ? r.number : atof(r.text.c_str());
    else return;
    if (v > s->maximum()) v = s->maximum();
    if (v < s->minimum()) v = s->minimum();
    s->value(v);
    changed_value(s);
  } else if (Fl_Valuator *val = dynamic_cast<Fl_Valuator*>(widget)) {
    double step = val->step() > 0 ? val->step() : (val->maximum() - val->minimum()) / 100;
    double v = val->value();
    if (r.action == ACCESSKIT_ACTION_INCREMENT) v += step;
    else if (r.action == ACCESSKIT_ACTION_DECREMENT) v -= step;
    else if (r.action == ACCESSKIT_ACTION_SET_VALUE)
      v = r.has_number ? r.number : atof(r.text.c_str());
    else return;
    double lo = val->minimum() < val->maximum() ? val->minimum() : val->maximum();
    double hi = val->minimum() < val->maximum() ? val->maximum() : val->minimum();
    val->value(v < lo ? lo : v > hi ? hi : v);
    changed_value(val);
  }
}

// Actions run from a timeout: a callback may open a menu or a dialog, which
// runs the event loop again
void run_requests(void *) {
  std::vector<Request> todo;
  {
    std::lock_guard<std::mutex> lock(request_mutex);
    if (requests.empty()) return;
    todo.push_back(requests.front());
    requests.erase(requests.begin());
    if (!requests.empty()) Fl::add_timeout(0.0, run_requests);
  }
  // wake the next Fl::wait(): a loop like that of the menus looks at what the
  // action did only when it returns
  wake();
  act(todo.front());
}

void wake_cb(int fd, void *) {
  char buf[64];
  while (read(fd, buf, sizeof(buf)) > 0) {}
  std::lock_guard<std::mutex> lock(request_mutex);
  if (!requests.empty() && !Fl::has_timeout(run_requests)) Fl::add_timeout(0.0, run_requests);
}

void check_cb(void *) {
  sync();
}

} // namespace

void fl_accessible_announce(const char *text) {
  if (!text || !*text) return;
  announcement = utf8(text);
  announcement_count++;
}

bool fl_accessible_active() { return listening.load(); }

void fl_accessibility_start() {
  static bool started = false;
  if (started) return;
  started = true;
  const char *env = getenv("FLTK_ACCESSIBILITY");
  if (env && !strcmp(env, "0")) return;
  if (pipe(wake_pipe) != 0) return;
  for (int i = 0; i < 2; i++) {
    fcntl(wake_pipe[i], F_SETFL, O_NONBLOCK);
    fcntl(wake_pipe[i], F_SETFD, FD_CLOEXEC);
  }
  Fl::add_fd(wake_pipe[0], FL_READ, wake_cb);
  Fl::add_check(check_cb);
}

#endif // FLTK_HAVE_ACCESSKIT
