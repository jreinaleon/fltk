// A program with most of the widgets, to check what screen readers see.
// Each callback prints what happened, so that a test can follow the actions.
#include <FL/Fl.H>
#include <FL/Fl_Window.H>
#include <FL/Fl_Menu_Bar.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Secret_Input.H>
#include <FL/Fl_Multiline_Input.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Slider.H>
#include <FL/Fl_Spinner.H>
#include <FL/Fl_Progress.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Check_Browser.H>
#include <FL/Fl_Tree.H>
#include <FL/Fl_Text_Editor.H>
#include <FL/Fl_Help_View.H>
#include <FL/Fl_Table.H>
#include <FL/fl_accessibility.H>
#include <stdio.h>

class Table : public Fl_Table {
  void draw_cell(TableContext, int, int, int, int, int, int) FL_OVERRIDE {}
public:
  Table(int x, int y, int w, int h) : Fl_Table(x, y, w, h) {
    rows(3); cols(2); col_width_all(60); end();
  }
};

static const char *cell(Fl_Table *, int r, int c) {
  static char text[32];
  snprintf(text, sizeof(text), "cell %d.%d", r + 1, c + 1);
  return text;
}

static void say(Fl_Widget *, void *what) {
  printf("callback %s\n", (const char*)what);
  fflush(stdout);
}

static void input_cb(Fl_Widget *w, void *) {
  printf("callback input %s\n", ((Fl_Input*)w)->value());
  fflush(stdout);
}

int main(int argc, char **argv) {
  Fl_Window window(640, 480, "Accessibility demo");
  Fl_Menu_Bar bar(0, 0, 640, 25);
  bar.add("&File/&Open...", FL_CTRL + 'o', say, (void*)"open");
  bar.add("&File/&Save", FL_CTRL + 's', say, (void*)"save");
  bar.add("&Edit/Copy", 0, say, (void*)"copy");

  Fl_Tabs tabs(10, 35, 620, 435);
  Fl_Group general(10, 60, 620, 410, "General");
  Fl_Input name(100, 70, 200, 25, "Name:");
  name.value("Jose");
  name.when(FL_WHEN_CHANGED);
  name.callback(input_cb);
  Fl_Secret_Input password(100, 100, 200, 25, "Password:");
  password.value("secret");
  Fl_Multiline_Input notes(100, 130, 200, 60, "Notes:");
  notes.value("first line\nsecond line\n");
  Fl_Button rename(100, 200, 100, 25, "&Rename");
  rename.callback(say, (void*)"rename");
  Fl_Check_Button remember(210, 200, 100, 25, "Remember");
  remember.callback(say, (void*)"remember");
  Fl_Choice color(100, 230, 150, 25, "Color:");
  color.add("Red|Green|Blue");
  color.value(0);
  color.callback(say, (void*)"color");
  Fl_Slider volume(100, 260, 200, 20, "Volume");
  volume.type(FL_HORIZONTAL);
  volume.bounds(0, 100);
  volume.step(10);
  volume.value(50);
  volume.callback(say, (void*)"volume");
  Fl_Spinner copies(100, 290, 80, 25, "Copies:");
  copies.value(1);
  copies.callback(say, (void*)"copies");
  Fl_Progress progress(100, 320, 200, 20, "Progress");
  progress.maximum(100);
  progress.value(30);
  Fl_Button icon(100, 350, 30, 30);
  icon.tooltip("Refresh the list");
  general.end();

  Fl_Group lists(10, 60, 620, 410, "Lists");
  Fl_Hold_Browser browser(20, 70, 180, 120, "Fruit");
  browser.add("Apple"); browser.add("Banana"); browser.add("Cherry");
  browser.value(2);
  browser.callback(say, (void*)"browser");
  Fl_Check_Browser checks(210, 70, 180, 120, "Options");
  checks.add("Sound"); checks.add("Network", 1);
  checks.callback(say, (void*)"checks");
  Fl_Tree tree(400, 70, 220, 120, "Folders");
  tree.add("Home/Documents"); tree.add("Home/Music"); tree.add("System");
  tree.callback(say, (void*)"tree");
  Fl_Text_Buffer buffer;
  buffer.text("Hello world\nThis is the editor\n");
  Fl_Text_Editor editor(20, 200, 300, 120, "Editor");
  editor.buffer(&buffer);
  Fl_Help_View help(330, 200, 290, 120, "Help");
  help.value("<html><body><h1>Title</h1><p>A paragraph &amp; more.</p></body></html>");
  Table table(20, 340, 300, 110);
  fl_accessible_table(&table, cell);
  lists.end();
  tabs.end();
  window.end();
  window.show(argc, argv);
  return Fl::run();
}
