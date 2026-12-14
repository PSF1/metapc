#include "wx-manager.h"
#include "wx-app.h"
#include "wx-config.h"
#include "wx-hostconfig.h"
#include "wx-machineinfo.h"
#include "wx-machinefile.h"
#include "wx-trw.h"
#include "wx-utils.h"
#include "release-check.h"

#include <wx/dcclient.h>
#include <wx/dir.h>
#include <wx/display.h>
#include <wx/statline.h>
#include <wx/filename.h>
#include <wx/snglinst.h>
#include <wx/stdpaths.h>
#include <wx/utils.h>
#include <wx/xrc/xmlres.h>
#include <wx/textfile.h>
#include <wx/process.h>

#include <algorithm>
#include <climits>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#endif

extern "C" {
#include "ibm.h"
#include "config.h"
#include "paths.h"
#include "cpu.h"
#include "mem_bios.h"
#include "model.h"
#include "mem.h"
#include "rom.h"
int emulator_check_roms(void);
}

/* How long a machine counts as "starting" after launch, until its process shows up as running. */
#define MANAGER_START_TIMEOUT_MS 20000
#define MANAGER_POLL_MS 1000

enum {
        ID_MGR_NEW = wxID_HIGHEST + 4000,
        ID_MGR_SETTINGS,
        ID_MGR_START,
        ID_MGR_STOP,
        ID_MGR_COPY,
        ID_MGR_RENAME,
        ID_MGR_DELETE,
        ID_MGR_FOLDER,
        ID_MGR_HOSTCONFIG,
        ID_MGR_EXPORT,
        ID_MGR_IMPORT,
        ID_MGR_CHECK_UPDATES,
        ID_MGR_UPDATE_REQUEST,
        ID_MGR_UPDATE_DOWNLOAD,
        ID_MGR_UPDATE_SKIP,
};

static const char *MGR_SECTION = "Machine Manager";

static wxBitmap load_bitmap(const char *name) {
        wxBitmap bitmap = wxXmlResource::Get()->LoadBitmap(name);
        return bitmap.IsOk() ? bitmap : wxNullBitmap;
}

/* ---------------------------------------------------------------- machine list */

class MachineListBox : public wxVListBox {
    public:
        MachineListBox(wxWindow *parent, ManagerFrame *manager)
                : wxVListBox(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE), manager(manager) {
                icon = load_bitmap("BITMAP_MGR_MACHINE");
                running = load_bitmap("BITMAP_RUNNING");
                SetBackgroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_LISTBOX));
        }

    private:
        ManagerFrame *manager;
        wxBitmap icon;
        wxBitmap running;

        wxCoord OnMeasureItem(size_t n) const override {
                wxClientDC dc(const_cast<MachineListBox *>(this));
                dc.SetFont(GetFont());
                int line = dc.GetCharHeight();
                int icon_h = icon.IsOk() ? icon.GetScaledHeight() : FromDIP(32);
                return std::max(icon_h, line * 2 + FromDIP(4)) + FromDIP(12);
        }

        void OnDrawItem(wxDC &dc, const wxRect &rect, size_t n) const override {
                if (n >= manager->machines.size())
                        return;
                const ManagerFrame::Machine &m = manager->machines[n];
                bool selected = IsSelected(n);
                wxColour text = wxSystemSettings::GetColour(selected ? wxSYS_COLOUR_HIGHLIGHTTEXT : wxSYS_COLOUR_LISTBOXTEXT);

                int pad = FromDIP(6);
                int x = rect.x + pad;
                if (icon.IsOk()) {
                        dc.DrawBitmap(icon, x, rect.y + (rect.height - icon.GetScaledHeight()) / 2, true);
                        x += icon.GetScaledWidth() + pad;
                }

                wxFont bold = GetFont().Bold();
                dc.SetFont(bold);
                dc.SetTextForeground(text);
                int line = dc.GetCharHeight();
                int top = rect.y + (rect.height - line * 2 - FromDIP(2)) / 2;
                dc.DrawText(m.name, x, top);

                dc.SetFont(GetFont());
                int y2 = top + line + FromDIP(2);
                wxString state;
                if (m.running) {
                        state = "Running";
                        if (running.IsOk()) {
                                dc.DrawBitmap(running, x, y2 + (line - running.GetScaledHeight()) / 2, true);
                                x += running.GetScaledWidth() + FromDIP(4);
                        }
                } else if (m.starting)
                        state = "Starting...";
                else
                        state = "Powered off";
                if (!selected)
                        dc.SetTextForeground(m.running ? wxColour(0, 120, 0) : wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
                dc.DrawText(state, x, y2);
        }
};

/* ---------------------------------------------------------------- manager frame */

ManagerFrame::ManagerFrame(Frame *app_frame)
        : wxFrame(NULL, wxID_ANY, "MetaPC Machine Manager", wxDefaultPosition, wxDefaultSize), app_frame(app_frame),
          timer(this), details_running(false), update_bar(NULL) {
        wx_set_app_icon(this);

        BuildMenu();
        BuildToolBar();

        splitter = new wxSplitterWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE | wxSP_3DSASH);
        splitter->SetMinimumPaneSize(FromDIP(160));
        list = new MachineListBox(splitter, this);
        details = new wxScrolledWindow(splitter, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxHSCROLL);
        details->SetScrollRate(FromDIP(10), FromDIP(10));
        details->SetBackgroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW));
        splitter->SplitVertically(list, details, FromDIP(260));
        splitter->SetSashGravity(0.0);

        update_bar = new wxInfoBar(this);
        update_bar->AddButton(ID_MGR_UPDATE_DOWNLOAD, "Download page");
        update_bar->AddButton(ID_MGR_UPDATE_SKIP, "Skip this version");
        update_bar->Bind(wxEVT_BUTTON, &ManagerFrame::OnUpdateBarButton, this);
        wxBoxSizer *sizer = new wxBoxSizer(wxVERTICAL);
        sizer->Add(update_bar, 0, wxEXPAND);
        sizer->Add(splitter, 1, wxEXPAND);
        SetSizer(sizer);

        CreateStatusBar();

        list->Bind(wxEVT_LISTBOX, [this](wxCommandEvent &) {
                UpdateCommands();
                UpdateDetails(false);
        });
        list->Bind(wxEVT_LISTBOX_DCLICK, &ManagerFrame::OnStart, this);
        list->Bind(wxEVT_CONTEXT_MENU, &ManagerFrame::OnContextMenu, this);
        list->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent &event) {
                if (event.GetKeyCode() == WXK_RETURN || event.GetKeyCode() == WXK_NUMPAD_ENTER) {
                        wxCommandEvent cmd;
                        OnStart(cmd);
                } else if (event.GetKeyCode() == WXK_DELETE) {
                        wxCommandEvent cmd;
                        OnDelete(cmd);
                } else
                        event.Skip();
        });

        Bind(wxEVT_MENU, &ManagerFrame::OnNew, this, ID_MGR_NEW);
        Bind(wxEVT_MENU, &ManagerFrame::OnSettings, this, ID_MGR_SETTINGS);
        Bind(wxEVT_MENU, &ManagerFrame::OnStart, this, ID_MGR_START);
        Bind(wxEVT_MENU, &ManagerFrame::OnStop, this, ID_MGR_STOP);
        Bind(wxEVT_MENU, &ManagerFrame::OnCopy, this, ID_MGR_COPY);
        Bind(wxEVT_MENU, &ManagerFrame::OnRename, this, ID_MGR_RENAME);
        Bind(wxEVT_MENU, &ManagerFrame::OnDelete, this, ID_MGR_DELETE);
        Bind(wxEVT_MENU, &ManagerFrame::OnOpenFolder, this, ID_MGR_FOLDER);
        Bind(wxEVT_MENU, &ManagerFrame::OnHostConfig, this, ID_MGR_HOSTCONFIG);
        Bind(wxEVT_MENU, &ManagerFrame::OnExport, this, ID_MGR_EXPORT);
        Bind(wxEVT_MENU, &ManagerFrame::OnImport, this, ID_MGR_IMPORT);
        Bind(wxEVT_MENU, &ManagerFrame::OnAbout, this, wxID_ABOUT);
        Bind(wxEVT_MENU, [this](wxCommandEvent &event) {
                SaveManagerSetting("check_updates", event.IsChecked() ? "1" : "0");
                if (event.IsChecked())
                        StartUpdateCheck();
        }, ID_MGR_CHECK_UPDATES);
#if wxUSE_WEBREQUEST
        Bind(wxEVT_WEBREQUEST_STATE, &ManagerFrame::OnUpdateRequest, this, ID_MGR_UPDATE_REQUEST);
#endif
        Bind(wxEVT_MENU, [this](wxCommandEvent &) { Close(); }, wxID_EXIT);
        Bind(wxEVT_CLOSE_WINDOW, &ManagerFrame::OnClose, this);
        Bind(wxEVT_TIMER, [this](wxTimerEvent &) { RefreshMachines(); });

        LoadGeometry();
        RefreshMachines(true);
        timer.Start(MANAGER_POLL_MS);
        list->SetFocus();
        CallAfter(&ManagerFrame::StartUpdateCheck);
}

ManagerFrame::~ManagerFrame() {
        timer.Stop();
#if wxUSE_WEBREQUEST
        if (update_request.IsOk() && update_request.GetState() == wxWebRequest::State_Active)
                update_request.Cancel();
#endif
}

void ManagerFrame::BuildMenu() {
        wxMenuBar *menubar = new wxMenuBar();

        wxMenu *file = new wxMenu();
#ifdef USE_NETWORKING
        file->Append(ID_MGR_HOSTCONFIG, "&Host network settings...");
        file->AppendSeparator();
#endif
        file->Append(ID_MGR_IMPORT, "&Import machine...\tCtrl+I");
        file->Append(ID_MGR_EXPORT, "&Export machine...\tCtrl+E");
        file->AppendSeparator();
        file->Append(ID_MGR_FOLDER, "&Open configs folder");
        file->AppendSeparator();
        file->Append(wxID_EXIT, "E&xit");
        menubar->Append(file, "&File");

        wxMenu *machine = new wxMenu();
        machine->Append(ID_MGR_NEW, "&New...\tCtrl+N");
        machine->Append(ID_MGR_SETTINGS, "&Settings...\tCtrl+S");
        machine->Append(ID_MGR_START, "S&tart\tCtrl+Enter");
        machine->Append(ID_MGR_STOP, "&Force stop...");
        machine->AppendSeparator();
        machine->Append(ID_MGR_COPY, "&Clone...");
        machine->Append(ID_MGR_RENAME, "&Rename...\tF2");
        machine->Append(ID_MGR_DELETE, "&Delete");
        menubar->Append(machine, "&Machine");

        wxMenu *help = new wxMenu();
        help->AppendCheckItem(ID_MGR_CHECK_UPDATES, "&Check for new versions at startup",
                              "Ask GitHub, when the manager opens, whether a newer MetaPC has been released");
        help->Check(ID_MGR_CHECK_UPDATES, wx_config_get_int(CFG_GLOBAL, MGR_SECTION, "check_updates", 1) != 0);
        help->AppendSeparator();
        help->Append(wxID_ABOUT, "&About MetaPC...");
        menubar->Append(help, "&Help");

        SetMenuBar(menubar);
}

void ManagerFrame::BuildToolBar() {
        wxToolBar *tb = CreateToolBar(wxTB_HORIZONTAL | wxTB_FLAT | wxTB_TEXT | wxTB_NODIVIDER);
        tb->AddTool(ID_MGR_NEW, "New", load_bitmap("BITMAP_MGR_NEW"), "Create a new machine");
        tb->AddTool(ID_MGR_SETTINGS, "Settings", load_bitmap("BITMAP_MGR_SETTINGS"), "Change the selected machine's hardware");
        tb->AddTool(ID_MGR_START, "Start", load_bitmap("BITMAP_MGR_START"), "Start the selected machine in a new window");
        tb->AddTool(ID_MGR_STOP, "Stop", load_bitmap("BITMAP_MGR_STOP"),
                    "Force the selected machine's process to stop (for a machine that does not respond)");
        tb->AddSeparator();
        tb->AddTool(ID_MGR_COPY, "Clone", load_bitmap("BITMAP_MGR_COPY"), "Copy the selected machine with its own copies of all its files");
        tb->AddTool(ID_MGR_RENAME, "Rename", load_bitmap("BITMAP_MGR_RENAME"), "Rename the selected machine");
        tb->AddTool(ID_MGR_DELETE, "Delete", load_bitmap("BITMAP_MGR_DELETE"), "Delete the selected machine");
#ifdef USE_NETWORKING
        tb->AddSeparator();
        tb->AddTool(ID_MGR_HOSTCONFIG, "Network", load_bitmap("BITMAP_MGR_NETWORK"), "Host network settings");
#endif
        tb->Realize();
}

wxString ManagerFrame::ConfigPath(const wxString &name) {
        char s[512];
        strcpy(s, configs_path);
        put_backslash(s);
        return wxString(s) + name + ".cfg";
}

int ManagerFrame::SelectedIndex() {
        int sel = list->GetSelection();
        return (sel >= 0 && sel < (int)machines.size()) ? sel : -1;
}

wxString ManagerFrame::SelectedName() {
        int sel = SelectedIndex();
        return sel >= 0 ? machines[sel].name : wxString();
}

void ManagerFrame::SelectName(const wxString &name) {
        for (size_t i = 0; i < machines.size(); i++) {
                if (machines[i].name == name) {
                        list->SetSelection(i);
                        list->ScrollToRow(i);
                        break;
                }
        }
        UpdateCommands();
        UpdateDetails(false);
}

bool ManagerFrame::IsRunning(const wxString &name) {
#ifdef _WIN32
        /* The machine holds a mutex with this name while it runs. A machine running with
           administrator rights (it uses a CompactFlash card) creates one this process may not
           open: being refused access still means it exists. */
        HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, wx_machine_instance_name(ConfigPath(name)).wc_str());
        if (mutex) {
                CloseHandle(mutex);
                return true;
        }
        return GetLastError() == ERROR_ACCESS_DENIED;
#else
        wxLogNull nolog;
        wxSingleInstanceChecker checker;
        if (!checker.Create(wx_machine_instance_name(ConfigPath(name))))
                return false;
        return checker.IsAnotherRunning();
#endif
}

/* Rescans the configs folder (machines may be added from outside) and each machine's state. */
void ManagerFrame::RefreshMachines(bool force_details) {
        wxArrayString names;
        wxDir dir(configs_path);
        wxString file;
        if (dir.IsOpened()) {
                for (bool found = dir.GetFirst(&file, "*.cfg", wxDIR_FILES); found; found = dir.GetNext(&file))
                        names.Add(wxFileName(file).GetName());
        }
        names.Sort([](const wxString &a, const wxString &b) { return a.CmpNoCase(b); });

        wxString selected = SelectedName();
        wxLongLong now = wxGetLocalTimeMillis();

        std::vector<Machine> updated;
        for (const wxString &name : names) {
                Machine m;
                m.name = name;
                m.running = IsRunning(name);
                m.starting = false;
                auto it = launch_times.find(name);
                if (it != launch_times.end()) {
                        if (m.running || now - it->second > MANAGER_START_TIMEOUT_MS)
                                launch_times.erase(it);
                        else
                                m.starting = true;
                }
                updated.push_back(m);
        }

        bool changed = updated.size() != machines.size();
        for (size_t i = 0; !changed && i < updated.size(); i++)
                changed = updated[i].name != machines[i].name || updated[i].running != machines[i].running ||
                          updated[i].starting != machines[i].starting;
        if (!changed && !force_details)
                return;

        machines = updated;
        list->SetItemCount(machines.size());
        int index = -1;
        for (size_t i = 0; i < machines.size(); i++)
                if (machines[i].name == selected)
                        index = i;
        if (index < 0 && !machines.empty())
                index = 0;
        list->SetSelection(index);
        list->RefreshAll();

        int running = 0;
        for (const Machine &m : machines)
                running += m.running;
        SetStatusText(wxString::Format("%d machine%s, %d running", (int)machines.size(), machines.size() == 1 ? "" : "s",
                                       running));

        UpdateCommands();
        UpdateDetails(force_details);
}

void ManagerFrame::UpdateCommands() {
        int sel = SelectedIndex();
        bool has = sel >= 0;
        bool busy = has && (machines[sel].running || machines[sel].starting);
        wxToolBar *tb = GetToolBar();
        wxMenuBar *mb = GetMenuBar();
        auto enable = [&](int id, bool on) {
                tb->EnableTool(id, on);
                mb->Enable(id, on);
        };
        enable(ID_MGR_SETTINGS, has && !busy);
        enable(ID_MGR_START, has && !busy);
        enable(ID_MGR_STOP, busy);
        enable(ID_MGR_COPY, has);
        enable(ID_MGR_RENAME, has && !busy);
        enable(ID_MGR_DELETE, has && !busy);
        mb->Enable(ID_MGR_EXPORT, has && !busy);
}

/* ---------------------------------------------------------------- details pane */

static wxStaticText *add_text(wxWindow *parent, const wxString &text, const wxFont &font,
                              const wxColour &colour = wxNullColour) {
        wxStaticText *t = new wxStaticText(parent, wxID_ANY, text, wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE);
        t->SetFont(font);
        if (colour.IsOk())
                t->SetForegroundColour(colour);
        t->SetLabel(text);
        /* On GTK the font set above reaches the widget through a CSS provider that is only applied on the next
           style update, so GetBestSize() still measures the text in the default font: bold labels came out cut
           in width and the larger title cut at the bottom. Measure the text with its real font as well. */
        wxSize size = t->GetBestSize();
        wxClientDC dc(t);
        dc.SetFont(font);
        wxCoord w, h;
        dc.GetMultiLineTextExtent(text, &w, &h);
        size.IncTo(wxSize(w, h));
        t->SetInitialSize(size);
        return t;
}

static void add_section(wxWindow *parent, wxSizer *sizer, const MachineInfoSection &section) {
        wxWindow *top = parent;
        wxBoxSizer *header = new wxBoxSizer(wxHORIZONTAL);
        wxBitmap bitmap = load_bitmap(section.icon.mb_str());
        if (bitmap.IsOk())
                header->Add(new wxStaticBitmap(top, wxID_ANY, bitmap), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, top->FromDIP(6));
        header->Add(add_text(top, section.title, top->GetFont().Bold()), 0, wxALIGN_CENTER_VERTICAL);
        sizer->Add(header, 0, wxLEFT | wxRIGHT | wxTOP, top->FromDIP(10));

        wxFlexGridSizer *grid = new wxFlexGridSizer(2, top->FromDIP(4), top->FromDIP(16));
        wxColour label_colour = wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT);
        for (const MachineInfoItem &item : section.items) {
                grid->Add(add_text(top, item.label + ":", top->GetFont(), label_colour));
                grid->Add(add_text(top, item.value, top->GetFont()));
        }
        sizer->Add(grid, 0, wxLEFT | wxTOP, top->FromDIP(32));
        sizer->Add(new wxStaticLine(top), 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, top->FromDIP(10));
}

void ManagerFrame::UpdateDetails(bool force) {
        int sel = SelectedIndex();
        wxString name = SelectedName();
        bool running = sel >= 0 && machines[sel].running;
        if (!force && name == details_shown && running == details_running)
                return;
        details_shown = name;
        details_running = running;

        details->Freeze();
        details->DestroyChildren();
        wxBoxSizer *sizer = new wxBoxSizer(wxVERTICAL);

        if (sel < 0) {
                sizer->Add(add_text(details,
                                    "No machines yet.\n\nUse New to create your first machine, or File > Import "
                                    "machine to add one exported to a .metapc file.",
                                    details->GetFont()),
                           0, wxALL, FromDIP(20));
        } else {
                wxString path = ConfigPath(name);
                loadconfig((char *)(const char *)path.mb_str());

                wxFont title_font = details->GetFont().Bold().Scaled(1.6f);
                sizer->Add(add_text(details, name, title_font), 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(12));
                wxString subtitle = wx_machine_model_name() + "  |  " + wx_machine_cpu_name() + "  |  " + wx_machine_memory();
                sizer->Add(add_text(details, subtitle, details->GetFont(), wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT)), 0,
                           wxLEFT | wxRIGHT | wxTOP, FromDIP(12));
                if (running)
                        sizer->Add(add_text(details,
                                            "This machine is running. Change its settings from its own window, or shut it down "
                                            "to change them here.",
                                            details->GetFont().Italic(), wxColour(0, 120, 0)),
                                   0, wxLEFT | wxRIGHT | wxTOP, FromDIP(12));
                sizer->Add(new wxStaticLine(details), 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(10));

                MachineInfoSection general = {"General", "BITMAP_GENERAL", {}};
                general.items.push_back({"Name", name});
                general.items.push_back({"State", running ? "Running" : "Powered off"});
                general.items.push_back({"Configuration file", path});
                add_section(details, sizer, general);
                for (const MachineInfoSection &section : wx_machine_info())
                        add_section(details, sizer, section);
                sizer->AddSpacer(FromDIP(12));
        }

        details->SetSizer(sizer, true);
        details->FitInside();
        details->Layout();
        details->Scroll(0, 0);
        details->Thaw();
}

/* ---------------------------------------------------------------- commands */

/* What is wrong with a name for a machine, or nothing. current: the machine's name now, which it
   may keep. */
wxString ManagerFrame::NameProblem(const wxString &name, const wxString &current) {
        if (name.empty())
                return "Enter a name for the machine.";
        if (name.find_first_of("/<>:\"\\|?*") != wxString::npos)
                return "The following characters cannot be in the name: /, <, >, :, \", \\, |, ?, *";
        if (name != current && wxFileExists(ConfigPath(name)))
                return "A configuration with that name already exists.";
        return wxString();
}

bool ManagerFrame::AskName(const wxString &title, wxString &name) {
        while (wx_textentrydialog(this, "Enter name:", title, name, 1, 64, name)) {
                wxString problem = NameProblem(name, wxString());
                if (!problem.empty()) {
                        wx_messagebox(this, problem, title, wxOK);
                        continue;
                }
                return true;
        }
        return false;
}

/* Loads the default settings, so a new machine starts clean instead of inheriting those of
   the machine shown last. cfg does not exist yet, so every setting takes its default. */
static void load_default_config(const wxString &cfg) { loadconfig((char *)(const char *)cfg.mb_str()); }

/* A new machine: its name and hardware, starting from its motherboard, all in the settings. */
void ManagerFrame::OnNew(wxCommandEvent &event) {
        load_default_config(ConfigPath(wxString::Format("new-machine-%ld", (long)wxGetLocalTime())));
        machine_roms_path[0] = 0;
        emulator_check_roms();
        has_been_inited = 0;
        wxString name;
        if (ConfigDialog::Open(this, name, true, [this](const wxString &n) { return NameProblem(n, wxString()); }, wxString())) {
                saveconfig((char *)(const char *)ConfigPath(name).mb_str());
                RefreshMachines(true);
                SelectName(name);
        }
        UpdateDetails(true);
}

void ManagerFrame::OnSettings(wxCommandEvent &event) {
        int sel = SelectedIndex();
        if (sel < 0 || machines[sel].running || machines[sel].starting)
                return;

        wxString cfg = ConfigPath(machines[sel].name);
        loadconfig((char *)(const char *)cfg.mb_str());
        /* Which ROM sets and video cards are there depends on the machine: it may carry ROMs of its own. */
        emulator_check_roms();
        has_been_inited = 0;
        wxString old_name = machines[sel].name, name = old_name;
        if (ConfigDialog::Open(this, name, false, [this, old_name](const wxString &n) { return NameProblem(n, old_name); },
                               cfg)) {
                saveconfig((char *)(const char *)cfg.mb_str());
                if (name != old_name)
                        RenameMachine(old_name, name);
                RefreshMachines(true);
                SelectName(name);
        }
        UpdateDetails(true);
}

void ManagerFrame::OnStart(wxCommandEvent &event) {
        int sel = SelectedIndex();
        if (sel < 0)
                return;
        Machine &m = machines[sel];
        if (m.running || m.starting)
                return;

        wxString exe = wxStandardPaths::Get().GetExecutablePath();
        wxString cfg = ConfigPath(m.name);
        wxWCharBuffer exe_w = exe.wc_str(), cfg_w = cfg.wc_str();
        const wchar_t *argv[] = {exe_w.data(), L"--config", cfg_w.data(), NULL};
        long pid = wxExecute(argv, wxEXEC_ASYNC);
        if (pid <= 0) {
                wx_messagebox(this, wxString::Format("Could not start \"%s\".", m.name), "MetaPC", wxOK | wxICON_ERROR);
                return;
        }
        pclog("Launched machine %s (pid %ld)\n", (const char *)m.name.mb_str(), pid);
        launch_times[m.name] = wxGetLocalTimeMillis();
        launch_pids[m.name] = pid;
        m.starting = true;
        list->RefreshRow(sel);
        UpdateCommands();
}

/* True if pid is a running process of this same program, so a stale pid file (whose number
   Windows may have given to another process since) never makes us kill something else. */
static bool is_our_process(long pid) {
        if (pid <= 0 || (unsigned long)pid == wxGetProcessId())
                return false;
#ifdef _WIN32
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
        if (!h)
                return false;
        wchar_t path[MAX_PATH * 2];
        DWORD len = MAX_PATH * 2;
        bool ok = QueryFullProcessImageNameW(h, 0, path, &len) != 0;
        DWORD code = 0;
        bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
        CloseHandle(h);
        if (!ok || !alive)
                return false;
        wxFileName running(wxString(path, len)), self(wxStandardPaths::Get().GetExecutablePath());
        return running.GetFullName().IsSameAs(self.GetFullName(), false);
#else
        return wxProcess::Exists(pid);
#endif
}

#ifdef _WIN32
/* A machine that runs with administrator rights (it uses a CompactFlash card) can only be
   stopped with them too: asks for them and stops it with taskkill. */
static bool kill_elevated(long pid) {
        wxString params = wxString::Format("/F /PID %ld", pid);
        SHELLEXECUTEINFOW sei;
        memset(&sei, 0, sizeof(sei));
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        sei.lpVerb = L"runas";
        sei.lpFile = L"taskkill.exe";
        sei.lpParameters = params.wc_str();
        sei.nShow = SW_HIDE;
        if (!ShellExecuteExW(&sei))
                return false;
        if (sei.hProcess) {
                WaitForSingleObject(sei.hProcess, 10000);
                CloseHandle(sei.hProcess);
        }
        return !is_our_process(pid);
}
#endif

/* The process id of a running (or starting) machine: the one it recorded itself, or else the
   one this manager launched. 0 if none is known. */
long ManagerFrame::MachinePid(const wxString &name) {
        wxTextFile file;
        wxString pid_file = wx_machine_pid_file(ConfigPath(name));
        if (wxFileExists(pid_file) && file.Open(pid_file) && file.GetLineCount() > 0) {
                long pid = 0;
                if (file.GetFirstLine().Trim().ToLong(&pid) && is_our_process(pid))
                        return pid;
        }
        auto it = launch_pids.find(name);
        if (it != launch_pids.end() && is_our_process(it->second))
                return it->second;
        return 0;
}

/* Kills the selected machine's process, for a machine that hangs or does not respond. A
   responsive machine should be shut down from its own window, which saves its state. */
void ManagerFrame::OnStop(wxCommandEvent &event) {
        int sel = SelectedIndex();
        if (sel < 0)
                return;
        Machine &m = machines[sel];
        if (!m.running && !m.starting)
                return;
        wxString name = m.name;

        long pid = MachinePid(name);
        if (!pid) {
                wx_messagebox(this,
                              wxString::Format("Could not find the process of \"%s\". If it is still running, close it "
                                               "from its own window or from the Task Manager.",
                                               name),
                              "MetaPC", wxOK | wxICON_ERROR);
                return;
        }

        wxMessageDialog dlg(this,
                            wxString::Format("Force \"%s\" to stop?\n\n"
                                             "Its process (pid %ld) will be terminated immediately, as if the computer "
                                             "lost power. Anything not saved inside the emulated machine is lost, the "
                                             "CMOS settings and the last window layout are not saved, and its disk "
                                             "images may be left inconsistent.\n\n"
                                             "Use this only when the machine does not respond. Otherwise shut it down "
                                             "from its own window.",
                                             name, pid),
                            "Force stop", wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
        dlg.SetYesNoLabels("&Force stop", "&Cancel");
        if (dlg.ShowModal() != wxID_YES)
                return;

        /* It may have exited while the question was open. */
        if (!is_our_process(pid)) {
                RefreshMachines(true);
                return;
        }
        pclog("Force stopping machine %s (pid %ld)\n", (const char *)name.mb_str(), pid);
        bool killed = wxKill(pid, wxSIGKILL, NULL, wxKILL_CHILDREN) == wxKILL_OK || !is_our_process(pid);
#ifdef _WIN32
        if (!killed)
                killed = kill_elevated(pid);
#endif
        if (!killed) {
                wx_messagebox(this, wxString::Format("Could not stop \"%s\".", name), "MetaPC", wxOK | wxICON_ERROR);
                return;
        }
        wxRemoveFile(wx_machine_pid_file(ConfigPath(name)));
        launch_times.erase(name);
        launch_pids.erase(name);
        /* The lock goes away with the process; give the system a moment to release it. */
        for (int i = 0; i < 20 && IsRunning(name); i++)
                wxMilliSleep(50);
        RefreshMachines(true);
}

void ManagerFrame::OnCopy(wxCommandEvent &event) {
        int sel = SelectedIndex();
        if (sel < 0)
                return;
        wxString old_name = machines[sel].name;
        /* Its disks are copied: they must not change while they are. */
        if (machines[sel].running || machines[sel].starting) {
                wx_messagebox(this, wxString::Format("Power off \"%s\" to clone it.", old_name), "Clone machine",
                              wxOK | wxICON_INFORMATION);
                return;
        }
        wxString name = old_name;
        if (!AskName("Clone machine", name))
                return;
        /* The clone gets copies of everything: it shares no files with the original. */
        if (!machine_file_clone(this, old_name, ConfigPath(old_name), name, ConfigPath(name))) {
                wx_messagebox(this, wxString::Format("\"%s\" was not cloned.", old_name), "Clone machine",
                              wxOK | wxICON_WARNING);
                RefreshMachines(true);
                return;
        }
        RefreshMachines(true);
        SelectName(name);
}

void ManagerFrame::OnRename(wxCommandEvent &event) {
        int sel = SelectedIndex();
        if (sel < 0 || machines[sel].running || machines[sel].starting)
                return;
        wxString old_name = machines[sel].name;
        wxString name = old_name;
        if (!AskName("Rename machine", name))
                return;
        RenameMachine(old_name, name);
        RefreshMachines(true);
        SelectName(name);
}

/* Renames a machine's configuration, its NVR files and its own folder. */
bool ManagerFrame::RenameMachine(const wxString &old_name, const wxString &name) {
        wxString cfg = ConfigPath(old_name);
        std::vector<wxString> nvr = machine_file_nvr(old_name);
        wxString folder = machine_file_folder(cfg);
        if (!wxRenameFile(cfg, ConfigPath(name), false)) {
                wx_messagebox(this, wxString::Format("Could not rename \"%s\".", old_name), "MetaPC", wxOK | wxICON_ERROR);
                return false;
        }
        cfg = ConfigPath(name);

        /* The NVR files go by the machine's name: renamed with it, it keeps its CMOS settings. */
        wxString failed;
        for (const wxString &f : nvr) {
                wxString suffix = wxFileName(f).GetFullName().Mid(old_name.length() + 1);
                if (!wxRenameFile(f, wxFileName(nvr_path, name + "." + suffix).GetFullPath(), true))
                        failed += "\n" + f;
        }
        /* Its own folder follows the new name too, unless another machine (a clone) uses its files. */
        if (!folder.empty() && machine_file_folder_users(folder, cfg).empty()) {
                wxString new_folder;
                if (!machine_file_move_folder(cfg, folder, name, new_folder))
                        failed += "\n" + folder;
        }
        if (!failed.empty())
                wx_messagebox(this, "These files kept their old name (they may be in use):" + failed, "Rename machine",
                              wxOK | wxICON_WARNING);
        return true;
}

/* Deletes the configuration, the NVR files and, if the user wants, the machine's own folder (its imported disks and ROMs).
   Files elsewhere, such as a disk image the user made, are never deleted. */
void ManagerFrame::OnDelete(wxCommandEvent &event) {
        int sel = SelectedIndex();
        if (sel < 0 || machines[sel].running || machines[sel].starting)
                return;
        wxString name = machines[sel].name;
        wxString cfg = ConfigPath(name);
        std::vector<wxString> nvr = machine_file_nvr(name);
        wxString folder = machine_file_folder(cfg);
        /* A configuration that does not point into its folder (damaged, or its files changed) still owns the folder of
           its name, unless another machine uses that one. */
        if (folder.empty())
                folder = machine_file_named_folder(name);
        wxArrayString users = machine_file_folder_users(folder, cfg);

        wxString message = wxString::Format("Do you want to delete \"%s\"?\n\nIts configuration and its CMOS/NVR "
                                            "settings will be deleted.",
                                            name);
        bool delete_folder = false;
        if (!folder.empty() && users.empty()) {
                message += wxString::Format("\n\nIt has a folder with disk images and ROM files (%s):\n%s\n\nDelete the "
                                            "folder too?",
                                            machine_file_folder_size(folder), folder);
                wxMessageDialog dlg(this, message, "Delete machine", wxYES_NO | wxCANCEL | wxNO_DEFAULT | wxICON_WARNING);
                dlg.SetYesNoCancelLabels("Delete it with its folder", "Keep the folder", "Cancel");
                int answer = dlg.ShowModal();
                if (answer == wxID_CANCEL)
                        return;
                delete_folder = answer == wxID_YES;
        } else {
                if (!folder.empty()) {
                        wxString list;
                        for (const wxString &u : users)
                                list += (list.empty() ? "\"" : ", \"") + u + "\"";
                        message += wxString::Format("\n\nIts folder is kept, because %s use%s its files too:\n%s", list,
                                                    users.size() == 1 ? "s" : "", folder);
                }
                if (wx_messagebox(this, message, "Delete machine", wxOK | wxCANCEL | wxICON_WARNING) != wxOK)
                        return;
        }

        wxString failed;
        if (!wxRemoveFile(cfg))
                failed += "\n" + cfg;
        for (const wxString &f : nvr)
                if (!wxRemoveFile(f))
                        failed += "\n" + f;
        if (delete_folder && !wxFileName::Rmdir(folder, wxPATH_RMDIR_RECURSIVE))
                failed += "\n" + folder;
        if (!failed.empty())
                wx_messagebox(this, "These could not be deleted (they may be in use):" + failed, "Delete machine",
                              wxOK | wxICON_WARNING);
        RefreshMachines(true);
}

/* A running machine's configuration and NVR files change while it runs: only a powered off one is exported. */
void ManagerFrame::OnExport(wxCommandEvent &event) {
        int sel = SelectedIndex();
        if (sel < 0)
                return;
        wxString name = machines[sel].name;
        if (machines[sel].running || machines[sel].starting || IsRunning(name)) {
                wx_messagebox(this, wxString::Format("Shut \"%s\" down before exporting it.", name), "MetaPC", wxOK);
                return;
        }
        machine_file_export(this, name, ConfigPath(name));
}

void ManagerFrame::OnImport(wxCommandEvent &event) {
        wxString name = machine_file_import(
                this, [this](const wxString &n) { return ConfigPath(n); },
                [this](wxString &n) { return AskName("Import machine", n); });
        if (name.empty())
                return;
        RefreshMachines(true);
        SelectName(name);
}

void ManagerFrame::OnOpenFolder(wxCommandEvent &event) { wxLaunchDefaultApplication(wxString(configs_path)); }

void ManagerFrame::OnHostConfig(wxCommandEvent &event) {
#ifdef USE_NETWORKING
        HostConfigDialog::Open(this);
#endif
}

void ManagerFrame::OnAbout(wxCommandEvent &event) {
        wx_show_about(this);
}

/* ---------------------------------------------------------------- new versions */

/* Asks GitHub for the list of releases; OnUpdateRequest tells the user if one is newer. Only the
   notice: the user downloads the new version from its page. Builds not made from a release tag
   ("vNext") have no version to compare, and do not ask. */
void ManagerFrame::StartUpdateCheck() {
#if wxUSE_WEBREQUEST
        bool known;
        version_compare(PCEM_VERSION_STRING, "v0.0.0", &known);
        if (!known || !wx_config_get_int(CFG_GLOBAL, MGR_SECTION, "check_updates", 1))
                return;
        if (update_request.IsOk() && update_request.GetState() == wxWebRequest::State_Active)
                return;
        update_request = wxWebSession::GetDefault().CreateRequest(this, RELEASE_CHECK_URL, ID_MGR_UPDATE_REQUEST);
        if (!update_request.IsOk())
                return;
        update_request.SetHeader("User-Agent", "MetaPC/" PCEM_VERSION_STRING " (+https://github.com/PSF1/metapc)");
        update_request.SetHeader("Accept", "application/vnd.github+json");
        update_request.Start();
#endif
}

#if wxUSE_WEBREQUEST
void ManagerFrame::OnUpdateRequest(wxWebRequestEvent &event) {
        /* No network, GitHub's rate limit, an answer it cannot read: nothing to tell. */
        if (event.GetState() != wxWebRequest::State_Completed)
                return;
        wxWebResponse response = event.GetResponse();
        if (!response.IsOk() || response.GetStatus() != 200)
                return;
        ReleaseInfo release;
        if (!release_check_newer(response.AsString().ToStdString(wxConvUTF8), PCEM_VERSION_STRING, release))
                return;
        update_tag = wxString::FromUTF8(release.tag);
        update_url = wxString::FromUTF8(release.url);
        if (update_tag == wx_config_get_string(CFG_GLOBAL, MGR_SECTION, "skip_version", ""))
                return;
        wxString current = wxString(PCEM_VERSION_STRING).BeforeFirst(' ');
        update_bar->ShowMessage(wxString::Format("MetaPC %s is available (this is %s).", update_tag, current),
                                wxICON_INFORMATION);
        Layout();
}
#endif

void ManagerFrame::OnUpdateBarButton(wxCommandEvent &event) {
        if (event.GetId() == ID_MGR_UPDATE_DOWNLOAD)
                wxLaunchDefaultBrowser(update_url);
        else if (event.GetId() == ID_MGR_UPDATE_SKIP)
                SaveManagerSetting("skip_version", update_tag);
        else {
                event.Skip();
                return;
        }
        update_bar->Dismiss();
}

/* Saves one setting of the manager to pcem.cfg now. */
void ManagerFrame::SaveManagerSetting(const char *name, const wxString &value) {
        char global_config_file[512];
        append_filename(global_config_file, pcem_path, (char *)"pcem.cfg", 511);
        /* Other PCem processes write this file too: start from what is on disk now. */
        config_load(CFG_GLOBAL, global_config_file);
        wx_config_set_string(CFG_GLOBAL, MGR_SECTION, name, value.mb_str());
        saveconfig_global_only();
}

void ManagerFrame::OnContextMenu(wxContextMenuEvent &event) {
        wxPoint pos = event.GetPosition();
        if (pos != wxDefaultPosition) {
                wxPoint client = list->ScreenToClient(pos);
                int item = list->VirtualHitTest(client.y);
                if (item != wxNOT_FOUND) {
                        list->SetSelection(item);
                        UpdateCommands();
                        UpdateDetails(false);
                }
        }

        wxMenu menu;
        int sel = SelectedIndex();
        if (sel >= 0) {
                menu.Append(ID_MGR_START, "S&tart");
                menu.Append(ID_MGR_STOP, "&Force stop...");
                menu.Append(ID_MGR_SETTINGS, "&Settings...");
                menu.AppendSeparator();
                menu.Append(ID_MGR_COPY, "&Clone...");
                menu.Append(ID_MGR_RENAME, "&Rename...");
                menu.Append(ID_MGR_DELETE, "&Delete");
                menu.AppendSeparator();
                menu.Append(ID_MGR_EXPORT, "&Export...");
                bool busy = machines[sel].running || machines[sel].starting;
                menu.Enable(ID_MGR_START, !busy);
                menu.Enable(ID_MGR_STOP, busy);
                menu.Enable(ID_MGR_SETTINGS, !busy);
                menu.Enable(ID_MGR_RENAME, !busy);
                menu.Enable(ID_MGR_DELETE, !busy);
                menu.Enable(ID_MGR_EXPORT, !busy);
                menu.AppendSeparator();
        }
        menu.Append(ID_MGR_NEW, "&New...");
        menu.Append(ID_MGR_IMPORT, "&Import...");
        PopupMenu(&menu);
}

/* ---------------------------------------------------------------- persistence */

void ManagerFrame::LoadGeometry() {
        int w = wx_config_get_int(CFG_GLOBAL, MGR_SECTION, "width", 0);
        int h = wx_config_get_int(CFG_GLOBAL, MGR_SECTION, "height", 0);
        int x = wx_config_get_int(CFG_GLOBAL, MGR_SECTION, "x", INT_MIN);
        int y = wx_config_get_int(CFG_GLOBAL, MGR_SECTION, "y", INT_MIN);
        int sash = wx_config_get_int(CFG_GLOBAL, MGR_SECTION, "sash", 0);
        int maximized = wx_config_get_int(CFG_GLOBAL, MGR_SECTION, "maximized", 0);
        wxString selected = wx_config_get_string(CFG_GLOBAL, MGR_SECTION, "selected", "");

        if (w > 200 && h > 150)
                SetSize(w, h);
        else
                SetSize(FromDIP(wxSize(860, 560)));
        if (x != INT_MIN && y != INT_MIN)
                wx_place_window(this, x, y);
        else
                CenterOnScreen();
        if (sash > 0)
                splitter->SetSashPosition(sash);
        if (maximized)
                Maximize();

        RefreshMachines(true);
        if (!selected.empty())
                SelectName(selected);
}

void ManagerFrame::SaveGeometry() {
        char global_config_file[512];
        append_filename(global_config_file, pcem_path, (char *)"pcem.cfg", 511);
        /* Other PCem processes write this file too: start from what is on disk now. */
        config_load(CFG_GLOBAL, global_config_file);

        bool maximized = IsMaximized();
        if (!maximized && !IsIconized()) {
                wxRect r = GetRect();
                wx_config_set_int(CFG_GLOBAL, MGR_SECTION, "x", r.x);
                wx_config_set_int(CFG_GLOBAL, MGR_SECTION, "y", r.y);
                wx_config_set_int(CFG_GLOBAL, MGR_SECTION, "width", r.width);
                wx_config_set_int(CFG_GLOBAL, MGR_SECTION, "height", r.height);
        }
        wx_config_set_int(CFG_GLOBAL, MGR_SECTION, "maximized", maximized);
        wx_config_set_int(CFG_GLOBAL, MGR_SECTION, "sash", splitter->GetSashPosition());
        wx_config_set_string(CFG_GLOBAL, MGR_SECTION, "selected", SelectedName().mb_str());
        saveconfig_global_only();
}

void ManagerFrame::OnClose(wxCloseEvent &event) {
        timer.Stop();
        SaveGeometry();
        Destroy();
        app_frame->ManagerClosed();
}
