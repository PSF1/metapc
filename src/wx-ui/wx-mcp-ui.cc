/*
  MCP server: the machine's own windows (the status window and its menus, the
  settings dialog, message boxes, file dialogs), so that an agent can see and
  use them as a person would.

  The tools run in the server's threads; wxWidgets may only be used from the
  interface's thread, so they hand their work to it (CallAfter) and wait, for
  a while only: a button that opens a modal dialog does not return until the
  dialog closes, and the tool answers before that.

  Windows' own dialogs (message boxes, the file dialog) are not wxWidgets
  windows and block the interface's thread while open: on Windows they are
  found and used with the Win32 API, from the server's thread.

  ui_windows  the windows, top-level, with an id each
  ui_tree     the controls of one window, with an id each (c12, or h1A2B for
              Windows' own dialogs), its menus and the items of its trees
  ui_act      click, select, set_text, check, tree_select, menu, close
  ui_screenshot  a picture of one window
*/
#include <wx/wx.h>
#ifdef _WIN32
#include <windows.h>
#include <oleacc.h>
#endif
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/combobox.h>
#include <wx/dcmemory.h>
#include <wx/hyperlink.h>
#include <wx/listbox.h>
#include <wx/notebook.h>
#include <wx/radiobox.h>
#include <wx/radiobut.h>
#include <wx/spinctrl.h>
#include <wx/statbox.h>
#include <wx/tglbtn.h>
#include <wx/treectrl.h>

#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "mcp-ui.h"
#include "../mcp/mcp-server.h"

/* How long a tool waits for the interface's thread. */
#define GUI_TIMEOUT_MS 4000
/* How long an action waits for its handler: one that opens a modal dialog returns only when it closes. */
#define ACT_TIMEOUT_MS 1500

static std::string fmt(const char *f, ...) __attribute__((format(printf, 1, 2)));
static std::string fmt(const char *f, ...) {
        char buf[1024];
        va_list ap;
        va_start(ap, f);
        vsnprintf(buf, sizeof(buf), f, ap);
        va_end(ap);
        return buf;
}

static std::string utf8(const wxString &s) { return std::string(s.utf8_str()); }

/* Text for one line of a listing: quoted, on one line. */
static std::string quoted(const wxString &s) {
        wxString t = s;
        t.Replace("\r", "");
        t.Replace("\n", "\\n");
        t.Replace("\"", "\\\"");
        return "\"" + utf8(t) + "\"";
}

/* A menu or button label as shown: without the mnemonic's & and the accelerator after a tab. */
static wxString plain_label(const wxString &label) { return wxStripMenuCodes(label, wxStrip_All); }

static bool label_matches(const wxString &label, const wxString &wanted) {
        return plain_label(label).Strip(wxString::both).CmpNoCase(plain_label(wanted).Strip(wxString::both)) == 0;
}

/* ---------------------------------------------------------------- the interface's thread */

struct GuiCall {
        std::mutex lock;
        std::condition_variable done_cv;
        bool started = false, done = false;
        Json result;
};

/* Runs fn on the interface's thread. Returns false if it did not finish in time; *started then says
   whether it began (it may still be running: an action that opened a modal dialog). */
static bool on_gui(std::function<Json()> fn, int timeout_ms, Json &result, bool *started = NULL) {
        if (!wxTheApp) {
                result = mcp_error_result("The interface is not running.");
                return true;
        }
        std::shared_ptr<GuiCall> call = std::make_shared<GuiCall>();
        wxTheApp->CallAfter([call, fn]() {
                {
                        std::lock_guard<std::mutex> g(call->lock);
                        call->started = true;
                }
                Json r = fn();
                std::lock_guard<std::mutex> g(call->lock);
                call->result = r;
                call->done = true;
                call->done_cv.notify_all();
        });
        std::unique_lock<std::mutex> l(call->lock);
        bool finished = call->done_cv.wait_for(l, std::chrono::milliseconds(timeout_ms), [&]() { return call->done; });
        if (started)
                *started = call->started;
        if (finished)
                result = call->result;
        return finished;
}

static const char *gui_busy = "The interface does not answer: a dialog of Windows' own (a message box or a file dialog) is "
                              "probably open, and blocks it. Use ui_windows to find it, and ui_tree / ui_act on it.";

/* ---------------------------------------------------------------- window ids */

static std::string window_id(void *handle) { return fmt("w%llx", (unsigned long long)(uintptr_t)handle); }

static bool parse_window_id(const std::string &id, uintptr_t &out) {
        if (id.size() < 2 || id[0] != 'w')
                return false;
        char *end;
        out = (uintptr_t)strtoull(id.c_str() + 1, &end, 16);
        return *end == 0;
}

/* The wxWidgets top-level window with this id (interface's thread only). */
static wxTopLevelWindow *find_tlw(uintptr_t handle) {
        for (wxWindowList::compatibility_iterator n = wxTopLevelWindows.GetFirst(); n; n = n->GetNext()) {
                wxTopLevelWindow *w = wxDynamicCast(n->GetData(), wxTopLevelWindow);
                if (w && (uintptr_t)w->GetHandle() == handle)
                        return w;
        }
        return NULL;
}

/* The window an agent most likely means: the modal dialog on top, else the active window, else the first shown. */
static wxTopLevelWindow *default_tlw() {
        wxTopLevelWindow *shown = NULL, *active = NULL, *modal = NULL;
        for (wxWindowList::compatibility_iterator n = wxTopLevelWindows.GetFirst(); n; n = n->GetNext()) {
                wxTopLevelWindow *w = wxDynamicCast(n->GetData(), wxTopLevelWindow);
                if (!w || !w->IsShown())
                        continue;
                if (!shown)
                        shown = w;
                if (w->IsActive())
                        active = w;
                wxDialog *d = wxDynamicCast(w, wxDialog);
                if (d && d->IsModal())
                        modal = d;
        }
        return modal ? modal : active ? active : shown;
}

/* ---------------------------------------------------------------- Windows' own dialogs */

#ifdef _WIN32
static std::string class_name(HWND h) {
        char name[128] = "";
        GetClassNameA(h, name, sizeof(name));
        return name;
}

/* The handles of wxWidgets' top-level windows, asked of the interface's thread. NULL if it does not
   answer: a dialog of Windows' own (a message box, a file dialog) blocks it. */
static std::shared_ptr<std::set<uintptr_t>> wx_window_handles() {
        std::shared_ptr<std::set<uintptr_t>> handles = std::make_shared<std::set<uintptr_t>>();
        Json r;
        if (!on_gui(
                    [handles]() {
                            for (wxWindowList::compatibility_iterator n = wxTopLevelWindows.GetFirst(); n; n = n->GetNext())
                                    handles->insert((uintptr_t)n->GetData()->GetHandle());
                            return Json();
                    },
                    800, r))
                return NULL;
        return handles;
}

/* A dialog of Windows' own: class "#32770" (as wxWidgets' dialogs have too) and not a wxWidgets window. */
static bool is_native_dialog(HWND h, const std::shared_ptr<std::set<uintptr_t>> &wx) {
        return class_name(h) == "#32770" && (!wx || !wx->count((uintptr_t)h));
}

/* A window's text without sending it a message (works while its thread is busy). */
static wxString window_text_quick(HWND h) {
        wchar_t buf[1024];
        int n = InternalGetWindowText(h, buf, 1024);
        return wxString(buf, n);
}

/* The text of a control, asking it (edit controls keep their text themselves). */
static wxString window_text(HWND h) {
        wchar_t buf[4096];
        DWORD_PTR n = 0;
        if (!SendMessageTimeoutW(h, WM_GETTEXT, 4096, (LPARAM)buf, SMTO_ABORTIFHUNG, 1000, &n))
                return window_text_quick(h);
        return wxString(buf, (size_t)n);
}

struct EnumTop {
        std::vector<HWND> windows;
};

static BOOL CALLBACK enum_top(HWND h, LPARAM p) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId() && IsWindowVisible(h))
                ((EnumTop *)p)->windows.push_back(h);
        return TRUE;
}

static std::vector<HWND> process_windows() {
        EnumTop e;
        EnumWindows(enum_top, (LPARAM)&e);
        return e.windows;
}

static std::vector<HWND> native_dialogs() {
        std::vector<HWND> out;
        std::shared_ptr<std::set<uintptr_t>> wx = wx_window_handles();
        for (HWND h : process_windows())
                if (is_native_dialog(h, wx))
                        out.push_back(h);
        return out;
}

static BOOL CALLBACK enum_child(HWND h, LPARAM p) {
        ((std::vector<HWND> *)p)->push_back(h);
        return TRUE;
}

static std::vector<HWND> native_children(HWND dlg) {
        std::vector<HWND> out;
        EnumChildWindows(dlg, enum_child, (LPARAM)&out);
        return out;
}

/* What a Windows control is, or NULL for one not worth listing. */
static const char *native_kind(HWND h) {
        std::string c = class_name(h);
        LONG style = GetWindowLongW(h, GWL_STYLE);
        if (c == "Button") {
                switch (style & BS_TYPEMASK) {
                case BS_CHECKBOX:
                case BS_AUTOCHECKBOX:
                case BS_3STATE:
                case BS_AUTO3STATE:
                        return "checkbox";
                case BS_RADIOBUTTON:
                case BS_AUTORADIOBUTTON:
                        return "radio";
                case BS_GROUPBOX:
                        return "group";
                default:
                        return "button";
                }
        }
        if (c == "Static")
                return "text";
        if (c == "Edit")
                return "textbox";
        if (c == "ComboBox")
                return "combo";
        if (c == "SysListView32")
                return "list";
        if (c == "SysTreeView32")
                return "tree";
        return NULL;
}

/* The texts an accessible object shows (static texts, and the text of what has no window of its own),
   as Windows' accessibility API (MSAA) gives them. */
static void accessible_texts(IAccessible *acc, int depth, std::vector<wxString> &out) {
        long count = 0;
        if (depth > 8 || FAILED(acc->get_accChildCount(&count)) || count <= 0 || count > 500)
                return;
        std::vector<VARIANT> kids(count);
        long got = 0;
        if (FAILED(AccessibleChildren(acc, 0, count, kids.data(), &got)))
                return;
        for (long i = 0; i < got; i++) {
                VARIANT &v = kids[i];
                IAccessible *child = NULL;
                VARIANT self;
                VariantInit(&self);
                self.vt = VT_I4;
                self.lVal = CHILDID_SELF;
                IAccessible *on = acc;
                VARIANT which = v;
                if (v.vt == VT_DISPATCH && v.pdispVal &&
                    SUCCEEDED(v.pdispVal->QueryInterface(IID_IAccessible, (void **)&child))) {
                        on = child;
                        which = self;
                }
                if (v.vt == VT_I4 || child) {
                        VARIANT role;
                        VariantInit(&role);
                        BSTR name = NULL;
                        if (SUCCEEDED(on->get_accRole(which, &role)) && role.vt == VT_I4 &&
                            (role.lVal == ROLE_SYSTEM_STATICTEXT || role.lVal == ROLE_SYSTEM_TEXT) &&
                            SUCCEEDED(on->get_accName(which, &name)) && name && name[0])
                                out.push_back(wxString(name));
                        if (name)
                                SysFreeString(name);
                        VariantClear(&role);
                }
                if (child) {
                        accessible_texts(child, depth + 1, out);
                        child->Release();
                }
                VariantClear(&v);
        }
}

static std::vector<wxString> window_accessible_texts(HWND h) {
        static thread_local bool com_ready = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));
        std::vector<wxString> out;
        IAccessible *acc = NULL;
        if (com_ready && SUCCEEDED(AccessibleObjectFromWindow(h, OBJID_CLIENT, IID_IAccessible, (void **)&acc)) && acc) {
                accessible_texts(acc, 0, out);
                acc->Release();
        }
        return out;
}

static std::string native_tree(HWND dlg) {
        std::string out = fmt("%s Windows dialog %s\n", window_id(dlg).c_str(), quoted(window_text_quick(dlg)).c_str());
        /* A message box has only buttons and texts; a file dialog has fields, and the texts its parts
           give accessibility ("no items match your search") would only mislead. */
        bool message_box = true;
        for (HWND h : native_children(dlg)) {
                const char *kind = IsWindowVisible(h) ? native_kind(h) : NULL;
                if (kind && strcmp(kind, "button") && strcmp(kind, "text"))
                        message_box = false;
        }
        for (HWND h : native_children(dlg)) {
                if (!IsWindowVisible(h))
                        continue;
                /* Task dialogs (message boxes) draw their message themselves: read it through accessibility. */
                if (class_name(h) == "DirectUIHWND") {
                        if (!message_box)
                                continue;
                        for (const wxString &text : window_accessible_texts(h))
                                out += "   text " + quoted(text) + "\n";
                        continue;
                }
                const char *kind = native_kind(h);
                if (!kind)
                        continue;
                wxString text = !strcmp(kind, "textbox") ? window_text(h) : plain_label(window_text_quick(h));
                if (!strcmp(kind, "text") && text.empty())
                        continue;
                std::string line = fmt("h%llx %s %s", (unsigned long long)(uintptr_t)h, kind, quoted(text).c_str());
                if (!strcmp(kind, "checkbox") || !strcmp(kind, "radio")) {
                        DWORD_PTR state = 0;
                        SendMessageTimeoutW(h, BM_GETCHECK, 0, 0, SMTO_ABORTIFHUNG, 1000, &state);
                        line += state == BST_CHECKED ? " [x]" : " [ ]";
                }
                if (!IsWindowEnabled(h))
                        line += " (disabled)";
                out += line + "\n";
        }
        return out;
}

static bool parse_native_id(const std::string &id, HWND &out) {
        if (id.size() < 2 || id[0] != 'h')
                return false;
        char *end;
        out = (HWND)(uintptr_t)strtoull(id.c_str() + 1, &end, 16);
        return *end == 0 && IsWindow(out);
}

/* The control of a Windows dialog an action names: by id, or by its text. */
static HWND native_target(HWND dlg, const Json &args, std::string &error) {
        HWND h;
        const std::string &target = args["target"].as_string();
        if (parse_native_id(target, h))
                return h;
        wxString wanted = wxString::FromUTF8(target.c_str());
        HWND text = NULL;
        for (HWND c : native_children(dlg))
                if (IsWindowVisible(c) && native_kind(c) && label_matches(window_text_quick(c), wanted)) {
                        if (strcmp(native_kind(c), "text"))
                                return c;
                        if (!text)
                                text = c;
                }
        if (text)
                return text;
        error = "No control " + target + " in that dialog: see ui_tree.";
        return NULL;
}

static Json native_act(HWND dlg, const Json &args) {
        const std::string &action = args["action"].as_string();
        if (action == "close") {
                PostMessageW(dlg, WM_COMMAND, IDCANCEL, 0);
                return mcp_text_result("Asked the dialog to close (as Cancel or Esc).");
        }
        std::string error;
        HWND h = native_target(dlg, args, error);
        if (!h)
                return mcp_error_result(error);
        const char *kind = native_kind(h);
        if (action == "click") {
                PostMessageW(h, BM_CLICK, 0, 0);
                return mcp_text_result("Clicked " + quoted(window_text_quick(h)) + ".");
        }
        if (action == "set_text") {
                wxString value = wxString::FromUTF8(args["value"].as_string().c_str());
                DWORD_PTR r;
                if (!SendMessageTimeoutW(h, WM_SETTEXT, 0, (LPARAM)value.wc_str(), SMTO_ABORTIFHUNG, 2000, &r))
                        return mcp_error_result("The control did not take the text.");
                return mcp_text_result("Text set.");
        }
        if (action == "check") {
                DWORD_PTR state = 0;
                SendMessageTimeoutW(h, BM_GETCHECK, 0, 0, SMTO_ABORTIFHUNG, 1000, &state);
                bool want = args["value"].as_bool(true);
                if ((state == BST_CHECKED) != want)
                        PostMessageW(h, BM_CLICK, 0, 0);
                return mcp_text_result(want ? "Checked." : "Unchecked.");
        }
        if (action == "select" && kind && !strcmp(kind, "combo")) {
                wxString value = wxString::FromUTF8(args["value"].as_string().c_str());
                DWORD_PTR index = CB_ERR;
                SendMessageTimeoutW(h, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)value.wc_str(), SMTO_ABORTIFHUNG, 1000, &index);
                if (index == (DWORD_PTR)CB_ERR)
                        return mcp_error_result("The list has no item " + quoted(value) + ".");
                DWORD_PTR r;
                SendMessageTimeoutW(h, CB_SETCURSEL, index, 0, SMTO_ABORTIFHUNG, 1000, &r);
                PostMessageW(GetParent(h), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(h), CBN_SELCHANGE), (LPARAM)h);
                return mcp_text_result("Selected " + quoted(value) + ".");
        }
        return mcp_error_result("Action " + action + " does not apply to this control of a Windows dialog.");
}

/* A picture of a window, as Windows draws it (also when covered). Run on a thread of its own:
   PrintWindow waits for the window's thread. */
static bool capture_hwnd(HWND h, std::vector<uint32_t> &pixels, int &w, int &ht) {
        RECT r;
        if (!GetWindowRect(h, &r))
                return false;
        w = r.right - r.left;
        ht = r.bottom - r.top;
        if (w <= 0 || ht <= 0)
                return false;
        HDC screen = GetDC(NULL);
        HDC mem = CreateCompatibleDC(screen);
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -ht;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void *bits = NULL;
        HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
        bool ok = false;
        if (bmp && bits) {
                HGDIOBJ old = SelectObject(mem, bmp);
                /* 2: PW_RENDERFULLCONTENT, for windows drawn with DirectX/OpenGL too. */
                ok = PrintWindow(h, mem, 2) != 0;
                if (!ok)
                        ok = BitBlt(mem, 0, 0, w, ht, screen, r.left, r.top, SRCCOPY) != 0;
                GdiFlush();
                if (ok) {
                        const uint32_t *p = (const uint32_t *)bits;
                        pixels.assign(p, p + (size_t)w * ht);
                        for (uint32_t &px : pixels)
                                px &= 0xffffff;
                }
                SelectObject(mem, old);
                DeleteObject(bmp);
        }
        DeleteDC(mem);
        ReleaseDC(NULL, screen);
        return ok;
}
#endif

/* ---------------------------------------------------------------- the controls of a wxWidgets window */

/* The ids of the controls of the last listing; looked up again (and checked to still exist) by ui_act. */
static std::map<std::string, wxWindow *> control_ids;
static int next_control_id = 1;

static bool window_alive(wxWindow *root, wxWindow *w) {
        if (root == w)
                return true;
        for (wxWindowList::compatibility_iterator n = root->GetChildren().GetFirst(); n; n = n->GetNext())
                if (window_alive(n->GetData(), w))
                        return true;
        return false;
}

static bool really_shown(wxWindow *w) {
        for (; w; w = w->GetParent()) {
                if (!w->IsShown())
                        return false;
                if (w->IsTopLevel())
                        break;
        }
        return true;
}

/* The label a control has on screen: its own, or (choices, text boxes) the text just before it. */
static wxString control_label(wxWindow *w) {
        if (wxDynamicCast(w, wxButton) || wxDynamicCast(w, wxCheckBox) || wxDynamicCast(w, wxRadioButton) ||
            wxDynamicCast(w, wxToggleButton) || wxDynamicCast(w, wxStaticText) || wxDynamicCast(w, wxStaticBox) ||
            wxDynamicCast(w, wxRadioBox) || wxDynamicCast(w, wxHyperlinkCtrl)) {
                wxString label = plain_label(w->GetLabel());
                /* Buttons with only a picture: their tooltip says what they do. */
                if (label.empty())
                        label = w->GetToolTipText();
                return label;
        }
        wxWindow *parent = w->GetParent();
        if (!parent)
                return wxString();
        wxWindow *before = NULL;
        for (wxWindowList::compatibility_iterator n = parent->GetChildren().GetFirst(); n; n = n->GetNext()) {
                if (n->GetData() == w)
                        break;
                if (n->GetData()->IsShown())
                        before = n->GetData();
        }
        if (before && wxDynamicCast(before, wxStaticText))
                return plain_label(before->GetLabel());
        return wxString();
}

static const char *control_kind(wxWindow *w) {
        if (wxDynamicCast(w, wxToggleButton))
                return "toggle";
        if (wxDynamicCast(w, wxButton) || wxDynamicCast(w, wxBitmapButton))
                return "button";
        if (wxDynamicCast(w, wxCheckBox))
                return "checkbox";
        if (wxDynamicCast(w, wxRadioButton))
                return "radio";
        if (wxDynamicCast(w, wxRadioBox))
                return "radiobox";
        if (wxDynamicCast(w, wxChoice))
                return "choice";
        if (wxDynamicCast(w, wxComboBox))
                return "combo";
        if (wxDynamicCast(w, wxListBox))
                return "list";
        if (wxDynamicCast(w, wxSpinCtrl))
                return "spin";
        if (wxDynamicCast(w, wxTextCtrl))
                return "textbox";
        if (wxDynamicCast(w, wxTreeCtrl))
                return "tree";
        if (wxDynamicCast(w, wxHyperlinkCtrl))
                return "link";
        if (wxDynamicCast(w, wxStaticBox))
                return "group";
        if (wxDynamicCast(w, wxStaticText))
                return "text";
        if (wxDynamicCast(w, wxNotebook))
                return "tabs";
        return NULL;
}

/* The item chosen in a list, the first one if it takes several; -1 if none. */
static int list_selection(wxListBox *lb) {
        wxArrayInt chosen;
        return lb->GetSelections(chosen) > 0 ? chosen[0] : -1;
}

static std::string items_of(const wxArrayString &items, int selected) {
        std::string s;
        for (size_t i = 0; i < items.size(); i++)
                s += (i ? " | " : "") + std::string((int)i == selected ? "*" : "") + utf8(items[i]);
        return s;
}

static void list_tree_items(wxTreeCtrl *tree, wxTreeItemId item, int depth, std::string &out) {
        if (!item.IsOk())
                return;
        bool hidden_root = item == tree->GetRootItem() && tree->HasFlag(wxTR_HIDE_ROOT);
        if (!hidden_root) {
                out += std::string(6 + 2 * depth, ' ') + (tree->IsSelected(item) ? "* " : "- ") + utf8(tree->GetItemText(item));
                if (tree->ItemHasChildren(item) && !tree->IsExpanded(item))
                        out += " (+)";
                out += "\n";
        }
        if (!hidden_root && tree->ItemHasChildren(item) && !tree->IsExpanded(item))
                return;
        wxTreeItemIdValue cookie;
        for (wxTreeItemId c = tree->GetFirstChild(item, cookie); c.IsOk(); c = tree->GetNextChild(item, cookie))
                list_tree_items(tree, c, hidden_root ? depth : depth + 1, out);
}

static void list_controls(wxWindow *root, wxWindow *w, std::string &out) {
        for (wxWindowList::compatibility_iterator n = w->GetChildren().GetFirst(); n; n = n->GetNext()) {
                wxWindow *c = n->GetData();
                if (c->IsTopLevel() || !c->IsShown())
                        continue;
                const char *kind = control_kind(c);
                wxString label = kind ? control_label(c) : wxString();
                if (kind && !(!strcmp(kind, "text") && label.empty())) {
                        std::string id = fmt("c%d", next_control_id++);
                        control_ids[id] = c;
                        std::string line = id + " " + kind;
                        if (!label.empty())
                                line += " " + quoted(label);
                        wxString name = c->GetName();
                        if (name.StartsWith("IDC_") || name.StartsWith("ID_"))
                                line += " name=" + utf8(name);
                        if (wxChoice *ch = wxDynamicCast(c, wxChoice))
                                line += " = " + quoted(ch->GetStringSelection()) + "  [" + items_of(ch->GetStrings(), ch->GetSelection()) + "]";
                        else if (wxComboBox *cb = wxDynamicCast(c, wxComboBox))
                                line += " = " + quoted(cb->GetValue()) + "  [" + items_of(cb->GetStrings(), cb->GetSelection()) + "]";
                        else if (wxListBox *lb = wxDynamicCast(c, wxListBox))
                                line += "  [" + items_of(lb->GetStrings(), list_selection(lb)) + "]";
                        else if (wxRadioBox *rb = wxDynamicCast(c, wxRadioBox)) {
                                wxArrayString items;
                                for (unsigned i = 0; i < rb->GetCount(); i++)
                                        items.push_back(rb->GetString(i));
                                line += "  [" + items_of(items, rb->GetSelection()) + "]";
                        } else if (wxSpinCtrl *sp = wxDynamicCast(c, wxSpinCtrl))
                                line += fmt(" = %d (%d-%d)", sp->GetValue(), sp->GetMin(), sp->GetMax());
                        else if (wxTextCtrl *t = wxDynamicCast(c, wxTextCtrl))
                                line += " = " + quoted(t->GetValue());
                        else if (wxCheckBox *cb = wxDynamicCast(c, wxCheckBox))
                                line += cb->GetValue() ? " [x]" : " [ ]";
                        else if (wxRadioButton *rb = wxDynamicCast(c, wxRadioButton))
                                line += rb->GetValue() ? " (o)" : " ( )";
                        else if (wxToggleButton *tb = wxDynamicCast(c, wxToggleButton))
                                line += tb->GetValue() ? " [on]" : " [off]";
                        else if (wxHyperlinkCtrl *hl = wxDynamicCast(c, wxHyperlinkCtrl))
                                line += " -> " + utf8(hl->GetURL());
                        else if (wxNotebook *nb = wxDynamicCast(c, wxNotebook)) {
                                wxArrayString pages;
                                for (size_t i = 0; i < nb->GetPageCount(); i++)
                                        pages.push_back(nb->GetPageText(i));
                                line += "  [" + items_of(pages, nb->GetSelection()) + "]";
                        }
                        if (!c->IsEnabled())
                                line += " (disabled)";
                        out += line + "\n";
                        if (wxTreeCtrl *tree = wxDynamicCast(c, wxTreeCtrl))
                                list_tree_items(tree, tree->GetRootItem(), 0, out);
                }
                /* Containers (panels, scrolled windows, notebook pages) are walked, not listed. */
                if (!wxDynamicCast(c, wxChoice) && !wxDynamicCast(c, wxComboBox) && !wxDynamicCast(c, wxSpinCtrl) &&
                    !wxDynamicCast(c, wxTreeCtrl) && !wxDynamicCast(c, wxListBox))
                        list_controls(root, c, out);
        }
}

static void list_menu(wxMenu *menu, const wxString &path, std::string &out) {
        for (wxMenuItemList::compatibility_iterator n = menu->GetMenuItems().GetFirst(); n; n = n->GetNext()) {
                wxMenuItem *item = n->GetData();
                if (item->IsSeparator())
                        continue;
                wxString p = path + " > " + plain_label(item->GetItemLabel());
                if (item->GetSubMenu())
                        list_menu(item->GetSubMenu(), p, out);
                else {
                        out += "      " + utf8(p);
                        if (item->IsCheckable())
                                out += item->IsChecked() ? " [x]" : " [ ]";
                        if (!item->IsEnabled())
                                out += " (disabled)";
                        out += "\n";
                }
        }
}

static std::string tlw_kind(wxTopLevelWindow *w) {
        wxDialog *d = wxDynamicCast(w, wxDialog);
        if (d)
                return d->IsModal() ? "dialog (modal)" : "dialog";
        return "window";
}

static Json gui_tree(wxTopLevelWindow *w, bool menus) {
        control_ids.clear();
        next_control_id = 1;
        wxSize size = w->GetSize();
        std::string out = fmt("%s %s %s %dx%d\n", window_id(w->GetHandle()).c_str(), tlw_kind(w).c_str(),
                              quoted(w->GetTitle()).c_str(), size.x, size.y);
        wxFrame *frame = wxDynamicCast(w, wxFrame);
        if (frame && frame->GetMenuBar()) {
                wxMenuBar *bar = frame->GetMenuBar();
                if (menus) {
                        out += "menus (ui_act menu, value \"Menu > Item\"):\n";
                        for (size_t i = 0; i < bar->GetMenuCount(); i++)
                                list_menu(bar->GetMenu(i), plain_label(bar->GetMenuLabel(i)), out);
                } else {
                        out += "menus (ui_tree with menus true lists their items):";
                        for (size_t i = 0; i < bar->GetMenuCount(); i++)
                                out += " " + quoted(plain_label(bar->GetMenuLabel(i)));
                        out += "\n";
                }
        }
        out += "controls:\n";
        list_controls(w, w, out);
        return mcp_text_result(out);
}

/* The control an action names (interface's thread): by id from the last ui_tree, by name, or by its label. */
static wxWindow *gui_target(wxTopLevelWindow *w, const std::string &target, std::string &error) {
        auto it = control_ids.find(target);
        if (it != control_ids.end()) {
                if (window_alive(w, it->second))
                        return it->second;
                error = "Control " + target + " is gone (the window changed): call ui_tree again.";
                return NULL;
        }
        wxString wanted = wxString::FromUTF8(target.c_str());
        /* A control that does something wins over a text with the same words (the label in front of a list). */
        wxWindow *text = NULL;
        std::vector<wxWindow *> stack(1, w);
        while (!stack.empty()) {
                wxWindow *c = stack.back();
                stack.pop_back();
                const char *kind = control_kind(c);
                if (c != w && kind && really_shown(c) && (c->GetName() == wanted || label_matches(control_label(c), wanted))) {
                        if (strcmp(kind, "text") && strcmp(kind, "group"))
                                return c;
                        if (!text)
                                text = c;
                }
                for (wxWindowList::compatibility_iterator n = c->GetChildren().GetFirst(); n; n = n->GetNext())
                        if (!n->GetData()->IsTopLevel())
                                stack.insert(stack.begin(), n->GetData());
        }
        if (text)
                return text;
        error = "No control " + target + " in that window: see ui_tree.";
        return NULL;
}

static void send_command(wxWindow *c, wxEventType type, int value = 0, const wxString &text = wxString()) {
        wxCommandEvent e(type, c->GetId());
        e.SetEventObject(c);
        e.SetInt(value);
        e.SetString(text);
        c->GetEventHandler()->ProcessEvent(e);
}

/* An item of a list by its text (case ignored, or the only one that starts with it) or its number. */
static int find_item(const wxArrayString &items, const Json &value, std::string &error) {
        if (value.is_number()) {
                int i = (int)value.as_int();
                if (i >= 0 && i < (int)items.size())
                        return i;
                error = fmt("There is no item %d.", i);
                return -1;
        }
        wxString wanted = wxString::FromUTF8(value.as_string().c_str());
        int prefix = -1, prefixes = 0;
        for (size_t i = 0; i < items.size(); i++) {
                if (label_matches(items[i], wanted))
                        return (int)i;
                if (items[i].Lower().StartsWith(wanted.Lower())) {
                        prefix = (int)i;
                        prefixes++;
                }
        }
        if (prefixes == 1)
                return prefix;
        error = "No item " + quoted(wanted) + (prefixes > 1 ? " (more than one starts so)." : ".");
        return -1;
}

static wxTreeItemId find_tree_path(wxTreeCtrl *tree, const wxString &path) {
        wxTreeItemId item = tree->GetRootItem();
        wxArrayString parts = wxSplit(path, '>');
        if (parts.size() == 1 && path.Contains("/"))
                parts = wxSplit(path, '/');
        size_t i = 0;
        /* The root itself may be named first, unless it is hidden. */
        if (!tree->HasFlag(wxTR_HIDE_ROOT) && !parts.empty() && label_matches(tree->GetItemText(item), parts[0]))
                i = 1;
        else if (!tree->HasFlag(wxTR_HIDE_ROOT))
                return wxTreeItemId();
        for (; i < parts.size(); i++) {
                wxTreeItemIdValue cookie;
                wxTreeItemId found;
                for (wxTreeItemId c = tree->GetFirstChild(item, cookie); c.IsOk(); c = tree->GetNextChild(item, cookie))
                        if (label_matches(tree->GetItemText(c), parts[i])) {
                                found = c;
                                break;
                        }
                if (!found.IsOk())
                        return wxTreeItemId();
                item = found;
        }
        return item;
}

static wxMenuItem *find_menu_path(wxMenuBar *bar, const wxString &path) {
        wxArrayString parts = wxSplit(path, '>');
        if (parts.size() < 2)
                return NULL;
        for (size_t m = 0; m < bar->GetMenuCount(); m++) {
                if (!label_matches(bar->GetMenuLabel(m), parts[0]))
                        continue;
                wxMenu *menu = bar->GetMenu(m);
                wxMenuItem *item = NULL;
                for (size_t i = 1; i < parts.size() && menu; i++) {
                        item = NULL;
                        for (wxMenuItemList::compatibility_iterator n = menu->GetMenuItems().GetFirst(); n; n = n->GetNext())
                                if (!n->GetData()->IsSeparator() && label_matches(n->GetData()->GetItemLabel(), parts[i]))
                                        item = n->GetData();
                        if (!item)
                                return NULL;
                        menu = item->GetSubMenu();
                }
                return item;
        }
        return NULL;
}

/* Does the action (interface's thread). Handlers run as a person's click would run them. */
static Json gui_act(wxTopLevelWindow *w, const Json &args) {
        const std::string &action = args["action"].as_string();
        const Json &value = args["value"];

        if (action == "close") {
                w->Close();
                return mcp_text_result("Asked the window to close (as its close box: a dialog takes it as Cancel).");
        }
        if (action == "menu") {
                wxFrame *frame = wxDynamicCast(w, wxFrame);
                wxMenuItem *item = frame && frame->GetMenuBar()
                                           ? find_menu_path(frame->GetMenuBar(), wxString::FromUTF8(value.as_string().c_str()))
                                           : NULL;
                if (!item)
                        return mcp_error_result("No menu item " + value.as_string() + " (write it as \"Menu > Item\"): see ui_tree.");
                if (!item->IsEnabled())
                        return mcp_error_result("That menu item is disabled.");
                wxCommandEvent e(wxEVT_MENU, item->GetId());
                e.SetEventObject(frame);
                if (item->IsCheckable()) {
                        item->Check(!item->IsChecked());
                        e.SetInt(item->IsChecked());
                }
                frame->GetEventHandler()->ProcessEvent(e);
                return mcp_text_result("Chose " + value.as_string() + ".");
        }

        std::string error;
        wxWindow *c = gui_target(w, args["target"].as_string(), error);
        if (!c)
                return mcp_error_result(error);
        if (!c->IsEnabled())
                return mcp_error_result("That control is disabled.");
        std::string what = quoted(control_label(c));

        if (action == "click") {
                if (wxCheckBox *cb = wxDynamicCast(c, wxCheckBox)) {
                        cb->SetValue(!cb->GetValue());
                        send_command(c, wxEVT_CHECKBOX, cb->GetValue());
                } else if (wxRadioButton *rb = wxDynamicCast(c, wxRadioButton)) {
                        rb->SetValue(true);
                        send_command(c, wxEVT_RADIOBUTTON, 1);
                } else if (wxToggleButton *tb = wxDynamicCast(c, wxToggleButton)) {
                        tb->SetValue(!tb->GetValue());
                        send_command(c, wxEVT_TOGGLEBUTTON, tb->GetValue());
                } else if (wxDynamicCast(c, wxButton) || wxDynamicCast(c, wxBitmapButton)) {
                        /* A dialog's own buttons (OK, Cancel) are handled by the dialog when no handler takes them. */
                        send_command(c, wxEVT_BUTTON);
                } else if (wxDynamicCast(c, wxHyperlinkCtrl))
                        return mcp_error_result("Links open the host's web browser: they are not followed.");
                else
                        return mcp_error_result("That control cannot be clicked; use select, set_text, check or tree_select.");
                return mcp_text_result("Clicked " + what + ".");
        }
        if (action == "check") {
                wxCheckBox *cb = wxDynamicCast(c, wxCheckBox);
                if (!cb)
                        return mcp_error_result("That control is not a checkbox.");
                bool want = value.as_bool(true);
                if (cb->GetValue() != want) {
                        cb->SetValue(want);
                        send_command(c, wxEVT_CHECKBOX, want);
                }
                return mcp_text_result(std::string(want ? "Checked " : "Unchecked ") + what + ".");
        }
        if (action == "select") {
                int i = -1;
                if (wxChoice *ch = wxDynamicCast(c, wxChoice)) {
                        if ((i = find_item(ch->GetStrings(), value, error)) < 0)
                                return mcp_error_result(error);
                        ch->SetSelection(i);
                        send_command(c, wxEVT_CHOICE, i, ch->GetString(i));
                } else if (wxComboBox *cb = wxDynamicCast(c, wxComboBox)) {
                        if ((i = find_item(cb->GetStrings(), value, error)) < 0)
                                return mcp_error_result(error);
                        cb->SetSelection(i);
                        send_command(c, wxEVT_COMBOBOX, i, cb->GetString(i));
                } else if (wxListBox *lb = wxDynamicCast(c, wxListBox)) {
                        if ((i = find_item(lb->GetStrings(), value, error)) < 0)
                                return mcp_error_result(error);
                        /* a list that takes several adds to the ones chosen: choose this one alone */
                        if (lb->HasMultipleSelection())
                                lb->DeselectAll();
                        lb->SetSelection(i);
                        send_command(c, wxEVT_LISTBOX, i, lb->GetString(i));
                } else if (wxRadioBox *rb = wxDynamicCast(c, wxRadioBox)) {
                        wxArrayString items;
                        for (unsigned k = 0; k < rb->GetCount(); k++)
                                items.push_back(rb->GetString(k));
                        if ((i = find_item(items, value, error)) < 0)
                                return mcp_error_result(error);
                        rb->SetSelection(i);
                        send_command(c, wxEVT_RADIOBOX, i, rb->GetString(i));
                } else if (wxNotebook *nb = wxDynamicCast(c, wxNotebook)) {
                        wxArrayString pages;
                        for (size_t k = 0; k < nb->GetPageCount(); k++)
                                pages.push_back(nb->GetPageText(k));
                        if ((i = find_item(pages, value, error)) < 0)
                                return mcp_error_result(error);
                        nb->ChangeSelection(i);
                        nb->SetSelection(i);
                } else
                        return mcp_error_result("That control has no items to select.");
                return mcp_text_result(fmt("Selected item %d of ", i) + what + ".");
        }
        if (action == "set_text") {
                wxString text = value.is_number() ? wxString::Format("%lld", (long long)value.as_int())
                                                  : wxString::FromUTF8(value.as_string().c_str());
                if (wxSpinCtrl *sp = wxDynamicCast(c, wxSpinCtrl)) {
                        long v;
                        if (!text.ToLong(&v))
                                return mcp_error_result("A spin box takes a number.");
                        sp->SetValue((int)v);
                        wxSpinEvent e(wxEVT_SPINCTRL, c->GetId());
                        e.SetEventObject(c);
                        e.SetPosition(sp->GetValue());
                        c->GetEventHandler()->ProcessEvent(e);
                } else if (wxTextCtrl *t = wxDynamicCast(c, wxTextCtrl))
                        t->SetValue(text); /* sends wxEVT_TEXT */
                else if (wxComboBox *cb = wxDynamicCast(c, wxComboBox))
                        cb->SetValue(text);
                else
                        return mcp_error_result("That control takes no text.");
                return mcp_text_result("Text of " + what + " set.");
        }
        if (action == "tree_select") {
                wxTreeCtrl *tree = wxDynamicCast(c, wxTreeCtrl);
                if (!tree)
                        return mcp_error_result("That control is not a tree.");
                wxTreeItemId item = find_tree_path(tree, wxString::FromUTF8(value.as_string().c_str()));
                if (!item.IsOk())
                        return mcp_error_result("No tree item " + value.as_string() +
                                                " (write the path from the top, as \"Machine > Motherboard\").");
                tree->EnsureVisible(item);
                tree->SelectItem(item); /* sends the selection events */
                return mcp_text_result("Selected " + quoted(tree->GetItemText(item)) + ".");
        }
        return mcp_error_result("Unknown action " + action + ".");
}

/* ---------------------------------------------------------------- the tools */

Json mcp_ui_windows(const Json &args) {
        std::string out;
#ifdef _WIN32
        /* Listed with Win32, so it works while a dialog of Windows' own blocks the interface. */
        std::shared_ptr<std::set<uintptr_t>> wx = wx_window_handles();
        for (HWND h : process_windows()) {
                RECT r;
                GetWindowRect(h, &r);
                std::string kind = is_native_dialog(h, wx) ? "Windows dialog" : class_name(h) == "#32770" ? "dialog" : "window";
                if (!IsWindowEnabled(h))
                        kind += ", blocked by a dialog";
                if (h == GetForegroundWindow())
                        kind += ", foreground";
                out += fmt("%s %s %s %ldx%ld\n", window_id(h).c_str(), quoted(window_text_quick(h)).c_str(), kind.c_str(),
                           r.right - r.left, r.bottom - r.top);
        }
#else
        Json r;
        if (!on_gui(
                    []() {
                            std::string s;
                            for (wxWindowList::compatibility_iterator n = wxTopLevelWindows.GetFirst(); n; n = n->GetNext()) {
                                    wxTopLevelWindow *w = wxDynamicCast(n->GetData(), wxTopLevelWindow);
                                    if (w && w->IsShown())
                                            s += fmt("%s %s %s\n", window_id(w->GetHandle()).c_str(), quoted(w->GetTitle()).c_str(),
                                                     tlw_kind(w).c_str());
                            }
                            return mcp_text_result(s);
                    },
                    GUI_TIMEOUT_MS, r))
                return mcp_error_result(gui_busy);
        return r;
#endif
        if (out.empty())
                out = "No windows are shown.\n";
        return mcp_text_result(out);
}

/* The window a call names, or the one on top. On Windows, a dialog of Windows' own is preferred
   when none is named: it is the one waiting for an answer. */
#ifdef _WIN32
static HWND native_window(const Json &args) {
        uintptr_t id;
        if (args.has("window")) {
                if (parse_window_id(args["window"].as_string(), id) && IsWindow((HWND)id) &&
                    is_native_dialog((HWND)id, wx_window_handles()))
                        return (HWND)id;
                return NULL;
        }
        std::vector<HWND> d = native_dialogs();
        return d.empty() ? NULL : d.front();
}
#endif

static Json with_gui_window(const Json &args, std::function<Json(wxTopLevelWindow *)> fn, int timeout_ms,
                            bool action = false) {
        uintptr_t id = 0;
        bool named = args.has("window");
        if (named && !parse_window_id(args["window"].as_string(), id))
                return mcp_error_result("window is an id from ui_windows (w...).");
        Json r;
        bool started = false;
        if (!on_gui(
                    [named, id, fn]() {
                            wxTopLevelWindow *w = named ? find_tlw(id) : default_tlw();
                            if (!w)
                                    return mcp_error_result(named ? "No such window (it may have closed): see ui_windows."
                                                                  : "No window is shown.");
                            return fn(w);
                    },
                    timeout_ms, r, &started)) {
                if (action && started)
                        return mcp_text_result("Done, and still running: it opened a modal window (a dialog or a message "
                                               "box), probably. See ui_windows.");
                return mcp_error_result(gui_busy);
        }
        return r;
}

Json mcp_ui_tree(const Json &args) {
#ifdef _WIN32
        if (HWND h = native_window(args))
                return mcp_text_result(native_tree(h));
#endif
        bool menus = args["menus"].as_bool(false);
        return with_gui_window(
                args, [menus](wxTopLevelWindow *w) { return gui_tree(w, menus); }, GUI_TIMEOUT_MS);
}

Json mcp_ui_act(const Json &args) {
        if (!args["action"].is_string())
                return mcp_error_result("action is required.");
#ifdef _WIN32
        if (HWND h = native_window(args))
                return native_act(h, args);
#endif
        return with_gui_window(
                args, [args](wxTopLevelWindow *w) { return gui_act(w, args); }, ACT_TIMEOUT_MS, true);
}

Json mcp_ui_screenshot(const Json &args) {
        const std::string &path = args["save_path"].as_string();
#ifdef _WIN32
        HWND h = NULL;
        uintptr_t id;
        if (args.has("window")) {
                if (!parse_window_id(args["window"].as_string(), id) || !IsWindow((HWND)id))
                        return mcp_error_result("No such window: see ui_windows.");
                h = (HWND)id;
        } else if (HWND d = native_window(args))
                h = d;
        else {
                Json r;
                if (!on_gui(
                            []() {
                                    wxTopLevelWindow *w = default_tlw();
                                    return w ? mcp_text_result(window_id(w->GetHandle())) : mcp_error_result("No window is shown.");
                            },
                            GUI_TIMEOUT_MS, r))
                        return mcp_error_result(gui_busy);
                if (r["isError"].as_bool(false) || !parse_window_id(r["content"][(size_t)0]["text"].as_string(), id))
                        return r;
                h = (HWND)id;
        }
        /* PrintWindow waits for the window's thread: on a thread of its own, so a stuck window cannot stop the server. */
        struct Shot {
                std::mutex lock;
                std::condition_variable cv;
                bool done = false, ok = false;
                std::vector<uint32_t> pixels;
                int w = 0, h = 0;
        };
        std::shared_ptr<Shot> shot = std::make_shared<Shot>();
        std::thread([shot, h]() {
                std::vector<uint32_t> px;
                int w = 0, ht = 0;
                bool ok = capture_hwnd(h, px, w, ht);
                std::lock_guard<std::mutex> g(shot->lock);
                shot->ok = ok;
                shot->pixels.swap(px);
                shot->w = w;
                shot->h = ht;
                shot->done = true;
                shot->cv.notify_all();
        }).detach();
        std::unique_lock<std::mutex> l(shot->lock);
        if (!shot->cv.wait_for(l, std::chrono::milliseconds(GUI_TIMEOUT_MS), [&]() { return shot->done; }))
                return mcp_error_result("The window did not draw itself in time.");
        if (!shot->ok)
                return mcp_error_result("Could not capture the window (is it minimised?).");
        return mcp_png_result(shot->pixels.data(), shot->w, shot->h, path);
#else
        Json r;
        if (!on_gui(
                    [args, path]() {
                            uintptr_t id;
                            wxTopLevelWindow *w = args.has("window") && parse_window_id(args["window"].as_string(), id)
                                                          ? find_tlw(id)
                                                          : default_tlw();
                            if (!w)
                                    return mcp_error_result("No such window: see ui_windows.");
                            wxSize size = w->GetSize();
                            wxBitmap bmp(size.x, size.y);
                            wxMemoryDC mem(bmp);
                            wxWindowDC dc(w);
                            mem.Blit(0, 0, size.x, size.y, &dc, 0, 0);
                            mem.SelectObject(wxNullBitmap);
                            wxImage img = bmp.ConvertToImage();
                            std::vector<uint32_t> px((size_t)size.x * size.y);
                            const unsigned char *d = img.GetData();
                            for (size_t i = 0; i < px.size(); i++)
                                    px[i] = (d[i * 3] << 16) | (d[i * 3 + 1] << 8) | d[i * 3 + 2];
                            return mcp_png_result(px.data(), size.x, size.y, path);
                    },
                    GUI_TIMEOUT_MS, r))
                return mcp_error_result(gui_busy);
        return r;
#endif
}
