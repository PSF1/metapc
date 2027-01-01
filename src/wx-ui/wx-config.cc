#include "wx-config.h"
#include "wx-bios.h"
#include "wx-hdnew.h"
#include "wx-hdsize.h"
#include "wx-deviceconfig.h"
#include "wx-joystickconfig.h"
#include "wx-frontend.h"
#include "wx-machinefile.h"
#include "wx-romprobe.h"

#include <wx/choicdlg.h>
#include <wx/dirdlg.h>
#include <wx/filename.h>
#include <wx/hyperlink.h>
#include <wx/imaglist.h>
#include <wx/splitter.h>
#include <wx/statline.h>
#include <wx/utils.h>

#include <algorithm>
#include <memory>
#include <random>
#include <stdio.h>
#include <vector>

extern "C" {
#include "ibm.h"
#include "ide.h"
#include "config.h"
#include "cpu.h"
#include "device.h"
#include "fdd.h"
#include "gameport.h"
#include "serial.h"
#include "hdd.h"
#include "hdd_hostdisk.h"
#include "lpt.h"
#include "audio_route.h"
#include "model.h"
#include "board_io.h"
#include "multiio.h"
#include "board_parts.h"
#include "mouse.h"
#include "mem.h"
#include "mem_bios.h"
#include "rom.h"
#include "nethandler.h"
#include "nvr.h"
#include "scsi_cd.h"
#include "sound.h"
#include "sound_cms.h"
#include "sound_drives.h"
#include "sound_gus.h"
#include "sound_ssi2001.h"
#include "video.h"
#include "vid_voodoo.h"
#include "sdl2-emu.h"
#include "minivhd/minivhd.h"
#include "cdrom-image.h"
#include "disc.h"
#include "paths.h"
#include "tape_deck.h"
}

#if defined(__APPLE__) && defined(__MACH__)
#define fseeko64 fseeko
#define ftello64 ftello
#endif

#define ARRAY_SIZE(a) (int)(sizeof(a) / sizeof((a)[0]))

/* gfx when the machine has no video at all: a board without built-in video, and no card yet. */
#define NO_VIDEO (-1000)

/* Where each card sits, in the machine's configuration. */
#define SLOTS_SECTION "Slots"
/* The slots chosen for a board on a backplane ("isa16,isa16,pci"), or "none". */
#define BACKPLANE_KEY "backplane"

int has_been_inited = 0;

static const char *floppy_types[] = {"None",       "5.25\" 360k", "5.25\" 1.2M",        "5.25\" 1.2M Dual RPM",
                                     "3.5\" 720k", "3.5\" 1.44M", "3.5\" 1.44M 3-Mode", "3.5\" 2.88M"};
static const char *video_speeds[] = {"Default",      "8-bit",        "Slow 16-bit", "Fast 16-bit",
                                     "Slow VLB/PCI", "Mid  VLB/PCI", "Fast VLB/PCI"};
static const char *wait_states[] = {"System default", "0 W/S", "1 W/S", "2 W/S", "3 W/S",
                                    "4 W/S",          "5 W/S", "6 W/S", "7 W/S"};

/* Whether memory of this model is counted in MB (else in KB) where the user sets it. */
static bool memory_in_mb(int model_index) {
        return (models[model_index]->flags & MODEL_AT) && models[model_index]->ram_granularity < 128;
}

/* Whether the board takes a mouse of this type: a PS/2 one on its PS/2 mouse port (the real board's, when The
   Retro Web says, for the board being set up). */
int ConfigDialog::MouseValid(int type, int model_index) const {
        static const board_io_t unknown = BOARD_IO_ALL_UNKNOWN;
        int flags = models[model_index]->flags;
        if (((type & MOUSE_TYPE_IF_MASK) == MOUSE_TYPE_PS2) &&
            !board_io_ps2_mouse_port(model_index == model ? &io : &unknown, (flags & MODEL_PS2) != 0))
                return 0;
        if (((type & MOUSE_TYPE_IF_MASK) == MOUSE_TYPE_AMSTRAD) && !(flags & MODEL_AMSTRAD))
                return 0;
        if (((type & MOUSE_TYPE_IF_MASK) == MOUSE_TYPE_OLIM24) && !(flags & MODEL_OLIM24))
                return 0;
        return 1;
}

wxString ConfigDialog::NormalizeMacaddr(const wxString &text, bool *valid) {
        wxString s = text;
        s.Trim(true).Trim(false);
        *valid = true;
        if (s.empty())
                return s;

        wxString out;
        size_t pos = 0;
        for (int c = 0; c < 6; c++) {
                unsigned long byte;
                if (pos + 2 > s.length() || !s.Mid(pos, 2).ToULong(&byte, 16) || !wxIsxdigit(s[pos]) || !wxIsxdigit(s[pos + 1]) ||
                    (c == 0 && (byte & 1))) {
                        *valid = false;
                        return wxString();
                }
                out += wxString::Format("%02x", (unsigned)byte);
                pos += 2;
                if (c < 5) {
                        if (pos >= s.length() || (s[pos] != ':' && s[pos] != '-')) {
                                *valid = false;
                                return wxString();
                        }
                        out += ":";
                        pos++;
                }
        }
        if (pos != s.length()) {
                *valid = false;
                return wxString();
        }
        return out;
}

/* ---------------------------------------------------------------- the dialog */

ConfigDialog::ConfigDialog(wxWindow *parent, const wxString &name, bool is_new, bool name_fixed, NameCheck check_name,
                           const wxString &cfg_path, bool show_files)
        : wxDialog(parent, wxID_ANY, "Machine settings", wxDefaultPosition, wxDefaultSize,
                   wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
          is_new(is_new), check_name(check_name), cfg_path(cfg_path), rebuilding(false) {
        trw_board_fetching = false;
        trw_bios_fetching = -1;
        pauseEmulation = 1;

        wxBoxSizer *root = new wxBoxSizer(wxVERTICAL);

        wxBoxSizer *name_row = new wxBoxSizer(wxHORIZONTAL);
        name_row->Add(new wxStaticText(this, wxID_ANY, "Name:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
        name_ctrl = new wxTextCtrl(this, wxID_ANY, name);
        name_ctrl->SetMaxLength(64);
        name_ctrl->Enable(!name_fixed);
        name_row->Add(name_ctrl, 1, wxEXPAND);
        root->Add(name_row, 0, wxEXPAND | wxALL, FromDIP(10));

        wxSplitterWindow *split = new wxSplitterWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE | wxSP_3D);
        tree = new wxTreeCtrl(split, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                              wxTR_HAS_BUTTONS | wxTR_HIDE_ROOT | wxTR_LINES_AT_ROOT | wxTR_SINGLE | wxTR_FULL_ROW_HIGHLIGHT);
        detail = new wxScrolledWindow(split, wxID_ANY);
        detail->SetScrollRate(0, FromDIP(10));
        split->SetMinimumPaneSize(FromDIP(180));
        split->SplitVertically(tree, detail, FromDIP(340));
        split->SetSashGravity(0.0);
        root->Add(split, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(10));

        wxStaticText *note = new wxStaticText(this, wxID_ANY,
                                              "To move a machine to another folder or another computer, export it to a "
                                              ".metapc file (File > Export machine) and import that file again.");
        note->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
        root->Add(note, 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(10));

        wxStdDialogButtonSizer *buttons = new wxStdDialogButtonSizer();
        buttons->AddButton(new wxButton(this, wxID_OK));
        buttons->AddButton(new wxButton(this, wxID_CANCEL));
        buttons->Realize();
        root->Add(buttons, 0, wxEXPAND | wxALL, FromDIP(10));
        SetSizer(root);
        SetSize(FromDIP(wxSize(900, 640)));
        SetMinSize(FromDIP(wxSize(640, 420)));
        CentreOnParent();

        Bind(wxEVT_BUTTON, &ConfigDialog::OnOk, this, wxID_OK);
        Bind(wxEVT_BUTTON, &ConfigDialog::OnCancel, this, wxID_CANCEL);
        Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent &) {
                wxCommandEvent e;
                OnCancel(e);
        });
        tree->Bind(wxEVT_TREE_SEL_CHANGED, &ConfigDialog::OnTreeSelection, this);
        CreateTreeIcons();

        LoadFromConfig();
        BuildTree();
        Select(Key(show_files && !is_new ? NODE_FILES : NODE_BOARD, 0));
        if (is_new)
                name_ctrl->SetFocus();
        else
                tree->SetFocus();
}

/* ---------------------------------------------------------------- loading */

void ConfigDialog::LoadFromConfig() {
        limits = trw_load_limits();
        from_trw = limits.active;
        model = is_new ? -1 : (from_trw ? limits.model : ::model);
        own_rom_model = -1;
        use_own_roms = false;
        bios_path = model >= 0 && custom_bios_applies(models[model]->id) ? wxString(custom_bios_path) : wxString();

        cpu_manu = cpu_manufacturer;
        cpu_index = cpu;
        fpu = fpu_type;
        mem = mem_size;
        waitstates = cpu_waitstates;
        for (int k = 0; k < BOARD_PART_KINDS; k++)
                board_parts[k] = board_part_chosen[k];
        dynarec = cpu_use_dynarec;
        sync = enable_sync;
        drive_sounds = drive_sounds_enabled;
        gfx = gfxcard;
        video_speed_sel = video_speed + 1;
        voodoo = voodoo_enabled;
        multiio = MULTIIO;
        board_io_load(&io);
        cms = GAMEBLASTER;
        gus = GUS;
        ssi = SSI2001;
        sound = sound_card_current;
        hdd = hdd_controller_name[0] ? wxString(hdd_controller_name) : wxString("none");
#ifdef USE_NETWORKING
        net = network_card_current;
        macaddr = wx_config_get_string(CFG_MACHINE, NULL, "macaddr", "");
#else
        net = 0;
#endif
        fdd_type[0] = fdd_get_type(0);
        fdd_type[1] = fdd_get_type(1);
        for (int c = 0; c < NUM_DRIVES; c++) {
                drives[c] = {hdc[c].spt, hdc[c].hpc, hdc[c].tracks, wxString(ide_fn[c])};
                hd_chosen[c] = false;
        }
        cdrom_channel = ::cdrom_channel;
        zip_channel = ::zip_channel;
        cd_model = 0;
        for (int c = 0; c < MAX_CD_MODEL; c++)
                if (::cd_model && !strncmp(cd_get_model(c), ::cd_model, 40))
                        cd_model = c;
        cd_speed = ::cd_speed;
        cd_write_pacing = ::cd_write_pacing;
        lpt.assign(LPT_PORTS, 0);
        for (int n = 0; n < LPT_PORTS; n++)
                lpt[n] = lpt_device_get_from_internal_name(lpt_port_device[n]);
        tape_to = wxString(audio_connection_get("tape"));
        cd_to = wxString(audio_connection_get("cdrom"));
        cd_direct = ::cdrom_direct_audio;
        mouse = mouse_type;
        mouse_port = mouse_serial_port;
        joystick = joystick_type;
        joy_port = wxString(joystick_port);
        hd_changed = false;
        for (int c = 0; c < 2; c++)
                disc_fn[c] = wxString(discfns[c]);
        cd_image = wxString(image_path);
        tape_file = wxString(tape_deck_configured_path());
        roms_folder = wxString(machine_roms_path);
        for (int kind = 0; kind < MACHINE_MEDIA_KINDS; kind++)
                media[kind] = is_new ? std::vector<wxString>() : machine_media_get((MachineMediaKind)kind);
        for (int c = 0; c < CAT_COUNT; c++)
                slot_of[c] = -1;

        if (model < 0)
                return;
        SetLayout(true);
        /* On a board with built-in IDE the emulator's "ide" controller is that built-in one, not a card. */
        if ((models[model]->flags & MODEL_HAS_IDE) && hdd == "ide")
                hdd = "none";
        if (model_has_fixed_gfx(model))
                gfx = GFX_BUILTIN;
        else if (gfx == GFX_BUILTIN && !model_has_optional_gfx(model))
                gfx = NO_VIDEO;
        ClampCpu();
        LoadSlots();
}

/* The board's slots: the real board's or those of its model. A backplane's are as many as the machine was
   saved with (saved), within what the model takes. */
void ConfigDialog::SetLayout(bool saved) {
        const char *name = models[model]->internal_name;
        if (from_trw && limits.slots_known)
                layout = BoardLayout{limits.slots, true, limits.backplane};
        else
                layout = board_layout_for_model(name, Class());
        wxString text = saved ? wxString(wx_config_get_string(CFG_MACHINE, SLOTS_SECTION, BACKPLANE_KEY, "")) : wxString();
        /* Saved for a backplane, though the board's page that told so may be gone. */
        if (!layout.backplane && !text.empty())
                layout.backplane = BOARD_BUS_ISA16 | BOARD_BUS_PCI;
        if (!layout.backplane)
                return;
        BoardLayout chosen = layout;
        if (!text.empty())
                chosen = board_layout_from_string(std::string(text.utf8_str()));
        layout = board_backplane_layout(layout, board_slot_count(chosen, BOARD_BUS_ISA16), board_slot_count(chosen, BOARD_BUS_PCI),
                                        name, Class());
}

/* Another backplane: each card stays in its slot, counting those of its bus, while there is one. */
void ConfigDialog::SetBackplane(int isa, int pci) {
        BoardLayout before = layout;
        layout = board_backplane_layout(before, isa, pci, models[model]->internal_name, Class());
        for (int c = 0; c < CAT_COUNT; c++)
                slot_of[c] = board_slot_moved(before, slot_of[c], layout);
        PlaceCards();
}

/* The slots the cards were in, then every card gets one. */
void ConfigDialog::LoadSlots() {
        for (int c = 0; c < CAT_COUNT; c++) {
                int slot = wx_config_get_int(CFG_MACHINE, SLOTS_SECTION, CategoryKey((Category)c), 0);
                slot_of[c] = slot - 1;
        }
        PlaceCards();
}

/* ---------------------------------------------------------------- board */

BoardClass ConfigDialog::Class() const {
        BoardClass cls = {false, false, false, false};
        if (model < 0)
                return cls;
        int flags = models[model]->flags;
        cls.at = (flags & MODEL_AT) != 0;
        cls.pci = (flags & MODEL_PCI) != 0;
        cls.mca = (flags & MODEL_MCA) != 0;
        CPU *cpus = models[model]->cpu[0].cpus;
        cls.i486 = cpus && cpus[0].cpu_type >= CPU_i486SX;
        return cls;
}

bool ConfigDialog::BoardIsAt() const { return model >= 0 && (models[model]->flags & MODEL_AT); }

long ConfigDialog::BiosSize() const {
        return from_trw && limits.active && model == limits.model ? trw_model_bios_size(model) : 0;
}

/* The model's maximum memory, lowered to the board's for a machine made from a real board, in KB. */
int ConfigDialog::MaxMemory() const {
        int max = models[model]->max_ram;
        if (memory_in_mb(model))
                max *= 1024;
        if (from_trw && limits.active && model == limits.model && limits.max_ram_kb > 0 && limits.max_ram_kb < max)
                max = limits.max_ram_kb;
        int min = memory_in_mb(model) ? models[model]->min_ram * 1024 : models[model]->min_ram;
        return max < min ? min : max;
}

/* Keeps the CPU, FPU and memory within what the board takes. */
void ConfigDialog::ClampCpu() {
        int manus = 0;
        while (manus < 4 && models[model]->cpu[manus].cpus != NULL)
                manus++;
        if (cpu_manu >= manus)
                cpu_manu = manus - 1;
        if (cpu_manu < 0)
                cpu_manu = 0;
        CPU *cpus = models[model]->cpu[cpu_manu].cpus;
        int count = 0;
        while (cpus[count].cpu_type != -1)
                count++;
        if (cpu_index >= count)
                cpu_index = count - 1;
        if (cpu_index < 0)
                cpu_index = 0;
        if (from_trw && !trw_cpu_fits(limits, &cpus[cpu_index])) {
                for (int c = 0; c < count; c++)
                        if (trw_cpu_fits(limits, &cpus[c]))
                                cpu_index = c;
        }
        /* The FPU, if the CPU takes it. */
        bool found = false;
        for (int c = 0; fpu_get_name_from_index(model, cpu_manu, cpu_index, c); c++)
                if (fpu_get_type_from_index(model, cpu_manu, cpu_index, c) == fpu)
                        found = true;
        if (!found)
                fpu = fpu_get_type_from_index(model, cpu_manu, cpu_index, 0);
        int cpu_flags = cpus[cpu_index].cpu_flags;
        if (cpu_flags & CPU_REQUIRES_DYNAREC)
                dynarec = true;
        else if (!(cpu_flags & CPU_SUPPORTS_DYNAREC))
                dynarec = false;

        int gran = models[model]->ram_granularity * (memory_in_mb(model) ? 1024 : 1);
        int min = memory_in_mb(model) ? models[model]->min_ram * 1024 : models[model]->min_ram;
        mem &= ~(gran - 1);
        if (mem < min)
                mem = min;
        if (mem > MaxMemory())
                mem = MaxMemory();
}

/* What a new board brings: settings that depend on the board move to what it takes. */
void ConfigDialog::ApplyModelDefaults(int old_model) {
        if (old_model < 0) {
                cpu_manu = 0;
                cpu_index = 0;
                fpu = fpu_get_type(model, 0, 0, "none");
                mem = 4096;
        }
        ClampCpu();

        if (model_has_fixed_gfx(model) || model_has_optional_gfx(model))
                gfx = GFX_BUILTIN;
        else if (gfx == GFX_BUILTIN || gfx == NO_VIDEO || old_model < 0) {
                /* A board without video of its own needs a card: a plain one of its time. */
                gfx = NO_VIDEO;
                const char *wanted = BoardIsAt() ? "VGA" : "CGA";
                for (const Card &c : AllCards())
                        if (c.cat == CAT_VIDEO && c.device && !strcmp(c.device->name, wanted))
                                gfx = video_new_to_old(c.id);
        }
        if (models[model]->flags & MODEL_HAS_IDE) {
                if (hdd == "ide")
                        hdd = "none";
        } else if (old_model < 0 && BoardIsAt())
                /* AT machines get an IDE controller, so a hard disk can be added (and found by the
                   BIOS) without first choosing one. */
                hdd = "ide";
        /* A board with a PS/2 mouse port gets a PS/2 mouse on a new machine; a mouse the board cannot take
           goes. */
        std::vector<int> mouse_types;
        for (int c = 0; mouse_get_name(c); c++) {
                int type = mouse_get_type(c) & MOUSE_TYPE_IF_MASK;
                mouse_types.push_back(type == MOUSE_TYPE_SERIAL ? BOARD_MOUSE_SERIAL
                                      : type == MOUSE_TYPE_PS2  ? BOARD_MOUSE_PS2
                                                                : BOARD_MOUSE_OTHER);
        }
        mouse = board_mouse_for(mouse_types, BoardHasPs2MousePort(), mouse, old_model < 0, MouseValid(mouse_get_type(mouse), model));
}

void ConfigDialog::SetBoard(int new_model, bool trw, const TrwBoard *board) {
        int old_model = model;
        std::vector<wxString> before;
        for (int c = 0; c < CAT_COUNT; c++)
                if (CardPresent((Category)c))
                        before.push_back(CurrentCard((Category)c).name);

        model = new_model;
        from_trw = trw;
        trw_board_error.clear();
        if (trw) {
                trw_board = *board;
                limits = trw_board_limits(*board, model);
                trw_board_io(*board, &io);
        } else {
                limits = TrwLimits();
                io = BOARD_IO_ALL_UNKNOWN;
        }
        /* A new board has its own chips, except those the real board from The Retro Web has instead. */
        for (int k = 0; k < BOARD_PART_KINDS; k++)
                board_parts[k] = trw ? trw_board_part(*board, model, k) : wxString();
        SetLayout(false);
        ApplyModelDefaults(old_model);

        /* Cards the new board cannot take go. */
        std::vector<Card> all = AllCards();
        for (int c = 0; c < CAT_COUNT; c++) {
                if (!CardPresent((Category)c) || (c == CAT_VIDEO && (gfx == GFX_BUILTIN)))
                        continue;
                Card cur = CurrentCard((Category)c);
                bool offered = false;
                for (const Card &a : all)
                        offered |= a.cat == cur.cat && a.id == cur.id;
                if (!offered)
                        RemoveCard((Category)c);
        }
        /* A real board without serial or parallel ports had them on a card. */
        bool io_card_added = false;
        if (trw && io.serial == 0 && io.parallel == 0 && !multiio) {
                Card card;
                if (FindCard(CAT_IO, 0, card)) {
                        SetCard(card);
                        io_card_added = true;
                }
        }
        PlaceCards();

        /* Devices on parallel ports the new board does not have come off. */
        wxString ports_gone;
        for (int n = LptPorts(); n < LPT_PORTS; n++)
                if (lpt[n] > 0) {
                        ports_gone += wxString::Format("\nParallel port %d: %s", n + 1, lpt_device_get_name(lpt[n]));
                        lpt[n] = 0;
                }

        wxString mouse_moved;
        if (mouse_port >= SerialPorts()) {
                if (MouseIsSerial())
                        mouse_moved = wxString::Format("The new motherboard has no serial port %d: the mouse is on serial "
                                                       "port 1 now.",
                                                       mouse_port + 1);
                mouse_port = 0;
        }

        if (old_model >= 0) {
                wxString gone;
                for (const wxString &name : before) {
                        bool kept = false;
                        for (int c = 0; c < CAT_COUNT; c++)
                                if (CardPresent((Category)c) && CurrentCard((Category)c).name == name)
                                        kept = true;
                        if (!kept)
                                gone += "\n" + name;
                }
                wxString msg;
                if (!gone.empty())
                        msg = "These cards do not fit the new motherboard and were taken out:" + gone;
                if (!ports_gone.empty())
                        msg += wxString(msg.empty() ? "" : "\n\n") +
                               "The new motherboard does not have these parallel ports; their devices were disconnected:" +
                               ports_gone;
                if (!mouse_moved.empty())
                        msg += wxString(msg.empty() ? "" : "\n\n") + mouse_moved;
                if (io_card_added)
                        msg += wxString(msg.empty() ? "" : "\n\n") +
                               "The Retro Web lists no serial or parallel ports on this motherboard: machines like it had "
                               "them on a card. A multi-I/O card was put in for them, with two serial ports, a parallel "
                               "port and a game port; take it out if the machine should not have them.";
                if (!msg.empty())
                        wx_messagebox(this, msg, "Machine settings", wxOK | wxICON_INFORMATION);
        }
}

void ConfigDialog::ChooseKnownBoard() {
        wxArrayString names;
        std::vector<int> list_to_model;
        int sel = 0;
        for (int c = 0; models[c] != NULL; c++) {
                /* Chipset hardware for boards found on The Retro Web is not a board to pick. */
                if (models[c]->flags & MODEL_BOARD_ONLY)
                        continue;
                bool has_roms = romspresent[models[c]->id] || custom_bios_applies(models[c]->id);
                names.Add(has_roms ? wxString(models[c]->name) : wxString(models[c]->name) + " (needs ROM files)");
                if (c == model)
                        sel = (int)list_to_model.size();
                list_to_model.push_back(c);
        }
        wxSingleChoiceDialog dlg(this, "Motherboards MetaPC emulates:", "Choose a motherboard", names);
        dlg.SetSelection(sel);
        dlg.SetSize(FromDIP(wxSize(460, 520)));
        if (dlg.ShowModal() != wxID_OK)
                return;
        int new_model = list_to_model[dlg.GetSelection()];
        if (new_model == model && !from_trw)
                return;
        bios_path = custom_bios_applies(models[new_model]->id) ? wxString(custom_bios_path) : wxString();
        use_own_roms = false;
        SetBoard(new_model, false, NULL);
        Refresh(true);
}

void ConfigDialog::ChooseTrwBoard() {
        TrwSelection selection;
        if (!trw_choose_motherboard(this, selection))
                return;
        bios_path = selection.bios_path;
        use_own_roms = !selection.rom_files.empty();
        if (use_own_roms) {
                own_rom_files = selection.rom_files;
                own_rom_model = selection.model;
        }
        SetBoard(selection.model, true, &selection.board);
        Refresh(true);
}

/* ---------------------------------------------------------------- cards */

const char *ConfigDialog::CategoryKey(Category cat) {
        static const char *keys[CAT_COUNT] = {"video", "sound", "storage", "network", "cms", "gus", "ssi2001", "voodoo", "multiio"};
        return keys[cat];
}

wxString ConfigDialog::CategoryName(Category cat) {
        static const char *names[CAT_COUNT] = {"Video",          "Sound",          "Storage controller", "Network",
                                               "Sound (add-on)", "Sound (add-on)", "Sound (add-on)",     "3D accelerator",
                                               "Input/output"};
        return names[cat];
}

/* Every card this board can take, in any of its slots or none. */
std::vector<ConfigDialog::Card> ConfigDialog::AllCards() const {
        std::vector<Card> cards;
        if (model < 0)
                return cards;
        int model_flags = models[model]->flags;
        bool at = (model_flags & MODEL_AT) != 0, mca = (model_flags & MODEL_MCA) != 0, pci = (model_flags & MODEL_PCI) != 0;
        auto add = [&](Category cat, int id, const wxString &name, device_t *dev) {
                int flags = dev ? dev->flags : 0;
                /* The emulator's own limits: PCI cards on PCI boards, MCA cards on MCA boards only,
                   AT cards on AT boards. */
                if (((flags & DEVICE_PCI) && !pci) || (((flags & DEVICE_MCA) != 0) != mca) || ((flags & DEVICE_AT) && !at))
                        return;
                Card c;
                c.cat = cat;
                c.id = id;
                c.name = name;
                c.device = dev;
                c.buses = board_card_buses(dev ? dev->name : NULL, (flags & DEVICE_PCI) != 0, (flags & DEVICE_MCA) != 0,
                                           (flags & DEVICE_AT) != 0);
                c.needs_16bit = board_card_needs_16bit(dev ? dev->name : NULL);
                cards.push_back(c);
        };

        if (!model_has_fixed_gfx(model))
                for (int c = 0;; c++) {
                        char *s = video_card_getname(c);
                        if (!s[0])
                                break;
                        if (!video_card_available(c) || !gfx_present[video_new_to_old(c)])
                                continue;
                        add(CAT_VIDEO, c, s, video_card_getdevice(c, -1));
                }
        for (int c = 1;; c++) {
                char *s = sound_card_getname(c);
                if (!s[0])
                        break;
                if (sound_card_available(c))
                        add(CAT_SOUND, c, s, sound_card_getdevice(c));
        }
        for (int c = 1;; c++) {
                char *s = hdd_controller_get_name(c);
                if (!s[0])
                        break;
                int flags = hdd_controller_get_flags(c);
                if (((flags & DEVICE_PS1) != 0) != (models[model]->id == ROM_IBMPS1_2011))
                        continue;
                if (!hdd_controller_available(c))
                        continue;
                add(CAT_STORAGE, c, s, hdd_controller_get_device(hdd_controller_get_internal_name(c)));
        }
#ifdef USE_NETWORKING
        for (int c = 1;; c++) {
                char *s = network_card_getname(c);
                if (!s[0])
                        break;
                if (network_card_available(c))
                        add(CAT_NETWORK, c, s, network_card_getdevice(c));
        }
#endif
        add(CAT_CMS, 0, cms_device.name, &cms_device);
        add(CAT_GUS, 0, gus_device.name, &gus_device);
        add(CAT_SSI, 0, ssi2001_device.name, &ssi2001_device);
        add(CAT_VOODOO, 0, voodoo_device.name, &voodoo_device);
        add(CAT_IO, 0, multiio_device.name, &multiio_device);
        return cards;
}

bool ConfigDialog::CardPresent(Category cat) const {
        switch (cat) {
        case CAT_VIDEO:
                return gfx != GFX_BUILTIN && gfx != NO_VIDEO;
        case CAT_SOUND:
                return sound != 0;
        case CAT_STORAGE:
                return hdd != "none" && !hdd.empty();
        case CAT_NETWORK:
                return net != 0;
        case CAT_CMS:
                return cms;
        case CAT_GUS:
                return gus;
        case CAT_SSI:
                return ssi;
        case CAT_VOODOO:
                return voodoo;
        case CAT_IO:
                return multiio;
        default:
                return false;
        }
}

bool ConfigDialog::FindCard(Category cat, int id, Card &card) const {
        for (const Card &c : AllCards())
                if (c.cat == cat && c.id == id) {
                        card = c;
                        return true;
                }
        return false;
}

/* The card of a kind the machine has. It may be one the board cannot take (from an older
   configuration): it is still shown, so it can be taken out. */
ConfigDialog::Card ConfigDialog::CurrentCard(Category cat) const {
        int id = 0;
        switch (cat) {
        case CAT_VIDEO:
                id = video_old_to_new(gfx);
                break;
        case CAT_SOUND:
                id = sound;
                break;
        case CAT_STORAGE:
                for (int c = 0; hdd_controller_get_name(c)[0]; c++)
                        if (hdd == hdd_controller_get_internal_name(c))
                                id = c;
                break;
        case CAT_NETWORK:
                id = net;
                break;
        default:
                break;
        }
        Card card;
        if (FindCard(cat, id, card))
                return card;
        card.cat = cat;
        card.id = id;
        card.device = NULL;
        card.buses = 0;
        card.needs_16bit = false;
        switch (cat) {
        case CAT_VIDEO:
                card.name = video_card_getname(id);
                break;
        case CAT_SOUND:
                card.name = sound_card_getname(id);
                break;
        case CAT_STORAGE:
                card.name = hdd_controller_get_name(id);
                break;
#ifdef USE_NETWORKING
        case CAT_NETWORK:
                card.name = network_card_getname(id);
                break;
#endif
        default:
                card.name = CategoryName(cat);
                break;
        }
        return card;
}

void ConfigDialog::SetCard(const Card &card) {
        switch (card.cat) {
        case CAT_VIDEO:
                gfx = video_new_to_old(card.id);
                break;
        case CAT_SOUND:
                sound = card.id;
                break;
        case CAT_STORAGE:
                hdd = hdd_controller_get_internal_name(card.id);
                break;
        case CAT_NETWORK:
                net = card.id;
                break;
        case CAT_CMS:
                cms = true;
                break;
        case CAT_GUS:
                gus = true;
                break;
        case CAT_SSI:
                ssi = true;
                break;
        case CAT_VOODOO:
                voodoo = true;
                break;
        case CAT_IO:
                multiio = true;
                break;
        default:
                break;
        }
}

void ConfigDialog::RemoveCard(Category cat) {
        switch (cat) {
        case CAT_VIDEO:
                gfx = model >= 0 && model_has_optional_gfx(model) ? GFX_BUILTIN : NO_VIDEO;
                break;
        case CAT_SOUND:
                sound = 0;
                break;
        case CAT_STORAGE:
                hdd = "none";
                break;
        case CAT_NETWORK:
                net = 0;
                break;
        case CAT_CMS:
                cms = false;
                break;
        case CAT_GUS:
                gus = false;
                break;
        case CAT_SSI:
                ssi = false;
                break;
        case CAT_VOODOO:
                voodoo = false;
                break;
        case CAT_IO:
                multiio = false;
                break;
        default:
                break;
        }
        slot_of[cat] = -1;
}

bool ConfigDialog::Fits(const Card &card, int slot) const {
        return slot >= 0 && slot < (int)layout.slots.size() &&
               board_card_fits(card.buses, card.needs_16bit, layout.slots[slot], Class());
}

/* Every card the machine has gets a slot: the one it was in if it still fits, else a free one. */
void ConfigDialog::PlaceCards() {
        std::vector<BoardCard> cards;
        std::vector<int> cats;
        for (int c = 0; c < CAT_COUNT; c++) {
                if (!CardPresent((Category)c)) {
                        slot_of[c] = -1;
                        continue;
                }
                Card card = CurrentCard((Category)c);
                cards.push_back({card.buses, card.needs_16bit, slot_of[c]});
                cats.push_back(c);
        }
        std::vector<int> placed = board_place_cards(layout, Class(), cards);
        for (size_t i = 0; i < cats.size(); i++)
                slot_of[cats[i]] = placed[i];
}

int ConfigDialog::CardInSlot(int slot) const {
        for (int c = 0; c < CAT_COUNT; c++)
                if (slot_of[c] == slot && CardPresent((Category)c))
                        return c;
        return -1;
}

wxString ConfigDialog::SlotName(int slot) const { return wxString(board_slot_label(layout, slot)); }

/* Puts a card in a slot. The machine takes one card of each kind: one already in another slot
   makes way for it. */
void ConfigDialog::InsertCard(int slot, const Card &card) {
        if (CardPresent(card.cat)) {
                Card old = CurrentCard(card.cat);
                if (old.id != card.id || slot_of[card.cat] != slot) {
                        wxString where = slot_of[card.cat] >= 0 ? " in " + SlotName(slot_of[card.cat]) : wxString();
                        if (old.id != card.id &&
                            wx_messagebox(this,
                                          wxString::Format("MetaPC emulates one %s card per machine.\n\nTake out %s%s and "
                                                           "put %s in %s?",
                                                           CategoryName(card.cat).Lower(), old.name, where, card.name, SlotName(slot)),
                                          "Machine settings", wxYES_NO | wxICON_QUESTION) != wxYES)
                                return;
                }
        }
        int other = CardInSlot(slot);
        if (other >= 0 && other != card.cat)
                RemoveCard((Category)other);
        SetCard(card);
        slot_of[card.cat] = slot;
        PlaceCards();
        selected_key = Key(NODE_CARD, card.cat);
        Refresh(true);
}

/* ---------------------------------------------------------------- storage */

bool ConfigDialog::StorageIsMfm() const { return CardPresent(CAT_STORAGE) && hdd_controller_is_mfm((char *)(const char *)hdd.mb_str()); }

bool ConfigDialog::StorageIsIde() const {
        if (CardPresent(CAT_STORAGE))
                return hdd_controller_is_ide((char *)(const char *)hdd.mb_str()) != 0;
        return model >= 0 && (models[model]->flags & MODEL_HAS_IDE);
}

bool ConfigDialog::StorageIsScsi() const {
        return CardPresent(CAT_STORAGE) && hdd_controller_is_scsi((char *)(const char *)hdd.mb_str());
}

/* Whether the machine has something to attach drives to: a controller card, or built-in IDE. */
bool ConfigDialog::HasDriveController() const {
        return CardPresent(CAT_STORAGE) || (model >= 0 && (models[model]->flags & MODEL_HAS_IDE));
}

int ConfigDialog::DriveCount() const {
        if (!HasDriveController())
                return 0;
        if (StorageIsScsi())
                return NUM_DRIVES;
        if (StorageIsIde())
                return 4;
        return 2;
}

wxString ConfigDialog::DriveName(int c) const {
        if (StorageIsScsi())
                return wxString::Format("SCSI ID %i (%c:)", c, 'C' + c);
        if (StorageIsIde())
                return wxString::Format("%s %s (%c:)", (c & 2) ? "Secondary" : "Primary", (c & 1) ? "slave" : "master", 'C' + c);
        return wxString::Format("Drive %i (%c:)", c, 'C' + c);
}

device_t *ConfigDialog::VideoDevice() const {
        if (gfx == NO_VIDEO)
                return NULL;
        return video_card_getdevice(gfx == GFX_BUILTIN ? GFX_BUILTIN : video_old_to_new(gfx), model_getromset_from_model(model));
}

/* ---------------------------------------------------------------- the tree */

wxString ConfigDialog::Key(NodeKind kind, int index) { return wxString::Format("%d:%d", (int)kind, index); }

void ConfigDialog::CreateTreeIcons() {
        static const char *const names[ICON_COUNT] = {
                "BITMAP_TREE_MACHINE",   "BITMAP_MOTHERBOARD",   "BITMAP_VIDEO",         "BITMAP_SOUND",
                "BITMAP_NETWORK",        "BITMAP_TREE_FLOPPY",   "BITMAP_TREE_FLOPPY",   "BITMAP_TREE_DRIVE",
                "BITMAP_TREE_DRIVE",     "BITMAP_TREE_CDROM",    "BITMAP_FOLDER",        "BITMAP_PORT",
                "BITMAP_TREE_MOUSE",     "BITMAP_TREE_JOYSTICK", "BITMAP_TREE_SLOT_ISA8", "BITMAP_TREE_SLOT_ISA",
                "BITMAP_TREE_SLOT_EISA", "BITMAP_TREE_SLOT_VLB", "BITMAP_TREE_SLOT_PCI", "BITMAP_TREE_SLOT_AGP",
                "BITMAP_TREE_SLOT_MCA"};
        wxImageList *images = new wxImageList(16, 16, true, ICON_COUNT);
        for (int i = 0; i < ICON_COUNT; i++) {
                wxBitmap bitmap = wxXmlResource::Get()->LoadBitmap(names[i]);
                if (!bitmap.IsOk())
                        bitmap = wxBitmap(16, 16);
                /* A drive with nothing in it is shown greyed out. */
                if (i == ICON_FLOPPY_NONE || i == ICON_DRIVE_EMPTY)
                        bitmap = bitmap.ConvertToDisabled();
                images->Add(bitmap);
        }
        tree->AssignImageList(images);
}

/* The slot's icon shows its bus: the newest one it takes, as that is the one it looks like. */
int ConfigDialog::SlotIcon(int slot) const {
        int bus = layout.slots[slot];
        if (bus & BOARD_BUS_PCI)
                return ICON_SLOT_PCI;
        if (bus & BOARD_BUS_AGP)
                return ICON_SLOT_AGP;
        if (bus & BOARD_BUS_VLB)
                return ICON_SLOT_VLB;
        if (bus & BOARD_BUS_EISA)
                return ICON_SLOT_EISA;
        if (bus & BOARD_BUS_MCA)
                return ICON_SLOT_MCA;
        if (bus & BOARD_BUS_ISA16)
                return ICON_SLOT_ISA;
        return ICON_SLOT_ISA8;
}

ConfigDialog::TreeIcon ConfigDialog::CardIcon(Category cat) {
        switch (cat) {
        case CAT_VIDEO:
        case CAT_VOODOO:
                return ICON_VIDEO;
        case CAT_STORAGE:
                return ICON_DRIVE;
        case CAT_NETWORK:
                return ICON_NETWORK;
        case CAT_IO:
                return ICON_PORT;
        default:
                return ICON_SOUND;
        }
}

wxTreeItemId ConfigDialog::AddNode(const wxTreeItemId &parent, const wxString &label, TreeIcon icon, NodeKind kind, int index) {
        return tree->AppendItem(parent, label, icon, icon, new Node(kind, index));
}

void ConfigDialog::AddDrives(const wxTreeItemId &parent) {
        for (int c = 0; c < DriveCount(); c++) {
                wxString what;
                TreeIcon icon = ICON_DRIVE;
                if (c == cdrom_channel && !StorageIsMfm()) {
                        what = "CD-ROM";
                        icon = ICON_CDROM;
                } else if (c == zip_channel && !StorageIsMfm()) {
                        what = "Iomega Zip";
                        icon = ICON_FLOPPY;
                } else if (!drives[c].fn.empty())
                        what = wxFileName(drives[c].fn).GetFullName();
                else {
                        what = hd_chosen[c] || StorageIsMfm() ? "empty" : "none";
                        icon = ICON_DRIVE_EMPTY;
                }
                AddNode(parent, DriveName(c) + ": " + what, icon, NODE_DRIVE, c);
        }
}

void ConfigDialog::BuildTree() {
        rebuilding = true;
        tree->Freeze();
        tree->DeleteAllItems();
        wxTreeItemId root = tree->AddRoot("root");

        wxTreeItemId machine = AddNode(root, "Machine", ICON_MACHINE, NODE_MACHINE, 0);
        if (model < 0) {
                AddNode(machine, "Motherboard (not chosen)", ICON_BOARD, NODE_BOARD, 0);
                tree->ExpandAll();
                tree->Thaw();
                rebuilding = false;
                return;
        }

        wxString board_name = from_trw ? limits.board : wxString(models[model]->name);
        wxTreeItemId board = AddNode(machine, "Motherboard: " + board_name, ICON_BOARD, NODE_BOARD, 0);

        if (model_has_fixed_gfx(model) || model_has_optional_gfx(model)) {
                wxString label = "Video (integrated)";
                if (gfx != GFX_BUILTIN)
                        label += ": disabled";
                AddNode(board, label, ICON_VIDEO, NODE_INT_VIDEO, 0);
        }
        wxTreeItemId floppy = AddNode(board, "Floppy controller (integrated)", ICON_FLOPPY, NODE_INT_FLOPPY, 0);
        for (int c = 0; c < 2; c++)
                AddNode(floppy, wxString::Format("Drive %c: %s", 'A' + c, floppy_types[fdd_type[c]]),
                        fdd_type[c] ? ICON_FLOPPY : ICON_FLOPPY_NONE, NODE_FLOPPY, c);
        if (models[model]->flags & MODEL_HAS_IDE) {
                wxTreeItemId ide = AddNode(board, "IDE controller (integrated)", ICON_DRIVE, NODE_INT_IDE, 0);
                if (!CardPresent(CAT_STORAGE))
                        AddDrives(ide);
        }
        for (int n = 0; n < BoardLptPorts(); n++)
                AddNode(board, PortName(n) + ": " + lpt_device_get_name(lpt[n]), ICON_PORT, NODE_PORTS, n);
        for (int n = 0; n < BoardSerialPorts(); n++)
                AddNode(board, SerialName(n) + ": " + (MouseIsSerial() && mouse_port == n ? wxString(mouse_get_name(mouse)) : "None"),
                        ICON_PORT, NODE_SERIAL, n);
        if (KeyboardPort() != BOARD_KEYBOARD_NONE)
                AddNode(board, KeyboardPortName() + ": Keyboard", ICON_PORT, NODE_KBD_PORTS, 0);
        if (BoardHasPs2MousePort())
                AddNode(board, wxString("Mouse port (PS/2): ") + (MouseIsPs2() ? wxString(mouse_get_name(mouse)) : "None"),
                        ICON_PORT, NODE_KBD_PORTS, 1);
        AddGamePort(board, 0);

        for (int s = 0; s < (int)layout.slots.size(); s++) {
                wxTreeItemId slot = AddNode(board, SlotName(s), (TreeIcon)SlotIcon(s), NODE_SLOT, s);
                int cat = CardInSlot(s);
                if (cat >= 0) {
                        wxTreeItemId card = AddNode(slot, CurrentCard((Category)cat).name, CardIcon((Category)cat), NODE_CARD, cat);
                        if (cat == CAT_STORAGE)
                                AddDrives(card);
                        AddCardPorts(card, (Category)cat);
                }
        }

        bool unplaced = false;
        for (int c = 0; c < CAT_COUNT; c++)
                unplaced |= CardPresent((Category)c) && slot_of[c] < 0;
        if (unplaced) {
                wxTreeItemId none = AddNode(board, "Cards without a slot", ICON_FOLDER, NODE_UNPLACED, 0);
                for (int c = 0; c < CAT_COUNT; c++)
                        if (CardPresent((Category)c) && slot_of[c] < 0) {
                                wxTreeItemId card = AddNode(none, CurrentCard((Category)c).name, CardIcon((Category)c), NODE_CARD, c);
                                if (c == CAT_STORAGE)
                                        AddDrives(card);
                                AddCardPorts(card, (Category)c);
                        }
        }

        AddNode(root, "Cassette recorder: " + TapePlace(), ICON_PORT, NODE_TAPE, 0);
        if (cdrom_channel >= 0)
                AddNode(root, "CD drive's audio: " + CdPlace(), ICON_PORT, NODE_CD_AUDIO, 0);
        AddNode(root, wxString("Mouse: ") + mouse_get_name(mouse) + MousePlace(), ICON_MOUSE, NODE_MOUSE, 0);
        files_item = AddNode(root, FilesLabel(), ICON_FOLDER, NODE_FILES, 0);

        tree->ExpandAll();
        tree->Thaw();
        rebuilding = false;
}

static bool find_item(wxTreeCtrl *tree, const wxTreeItemId &parent, const wxString &key,
                      const std::function<wxString(wxTreeItemData *)> &key_of, wxTreeItemId &found) {
        wxTreeItemIdValue cookie;
        for (wxTreeItemId item = tree->GetFirstChild(parent, cookie); item.IsOk(); item = tree->GetNextChild(parent, cookie)) {
                if (key_of(tree->GetItemData(item)) == key) {
                        found = item;
                        return true;
                }
                if (find_item(tree, item, key, key_of, found))
                        return true;
        }
        return false;
}

void ConfigDialog::Select(const wxString &key) {
        wxTreeItemId found;
        auto key_of = [](wxTreeItemData *d) {
                Node *n = static_cast<Node *>(d);
                return n ? Key(n->kind, n->index) : wxString();
        };
        if (!find_item(tree, tree->GetRootItem(), key, key_of, found))
                find_item(tree, tree->GetRootItem(), Key(NODE_BOARD, 0), key_of, found);
        if (!found.IsOk())
                return;
        selected_key.clear();
        tree->SelectItem(found);
        tree->EnsureVisible(found);
        if (selected_key != key_of(tree->GetItemData(found))) {
                selected_key = key_of(tree->GetItemData(found));
                ShowDetail();
        }
}

void ConfigDialog::OnTreeSelection(wxTreeEvent &event) {
        if (rebuilding)
                return;
        Node *n = static_cast<Node *>(tree->GetItemData(event.GetItem()));
        if (!n)
                return;
        wxString key = Key(n->kind, n->index);
        if (key == selected_key)
                return;
        selected_key = key;
        /* The settings are rebuilt after the event: a control may be the one that sent it. */
        CallAfter([this]() { ShowDetail(); });
}

/* After a change: the tree shows it, and the settings shown are rebuilt if they depend on it. The
   item selected stays selected, or the one selected_key was set to. */
void ConfigDialog::Refresh(bool rebuild_detail) {
        CallAfter([this, rebuild_detail]() {
                wxString key = selected_key;
                BuildTree();
                wxTreeItemId found;
                auto key_of = [](wxTreeItemData *d) {
                        Node *n = static_cast<Node *>(d);
                        return n ? Key(n->kind, n->index) : wxString();
                };
                if (!find_item(tree, tree->GetRootItem(), key, key_of, found)) {
                        Select(Key(NODE_BOARD, 0));
                        return;
                }
                rebuilding = true;
                tree->SelectItem(found);
                tree->EnsureVisible(found);
                rebuilding = false;
                selected_key = key;
                if (rebuild_detail)
                        ShowDetail();
        });
}

/* ---------------------------------------------------------------- settings panels */

wxStaticText *ConfigDialog::AddTitle(wxSizer *s, const wxString &title) {
        wxStaticText *t = new wxStaticText(detail, wxID_ANY, title);
        t->SetFont(t->GetFont().Bold().Larger());
        s->Add(t, 0, wxBOTTOM, FromDIP(8));
        return t;
}

wxStaticText *ConfigDialog::AddText(wxSizer *s, const wxString &text, bool grey) {
        wxStaticText *t = new wxStaticText(detail, wxID_ANY, text);
        if (grey)
                t->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
        /* the panel scrolls only up and down: wrap to its width (less its margins) */
        int width = FromDIP(520), room = detail->GetClientSize().x - FromDIP(24 + 8);
        if (room > FromDIP(160) && room < width)
                width = room;
        t->Wrap(width);
        s->Add(t, 0, wxBOTTOM, FromDIP(8));
        return t;
}

/* A wxChoice asks for the width of its longest item (a BIOS file name, a Retro Web BIOS label...), and the
   panel does not scroll sideways, so a long item pushed the controls out of the window on the right.
   A choice asks for at most a fixed width: the ones that expand still fill the row, the list opens wide. */
void ConfigDialog::LimitChoiceWidths(wxWindow *parent) {
        for (wxWindow *w : parent->GetChildren()) {
                if (wxChoice *c = wxDynamicCast(w, wxChoice)) {
                        int best = c->GetBestSize().x, limit = FromDIP(160);
                        if (best > limit)
                                c->SetMinSize(wxSize(limit, -1));
                }
                LimitChoiceWidths(w);
        }
}

void ConfigDialog::AddDeviceSettings(wxSizer *s, device_t *device, const wxString &heading) {
        if (!DeviceConfigPanel::HasSettings(device))
                return;
        s->Add(new wxStaticLine(detail), 0, wxEXPAND | wxTOP | wxBOTTOM, FromDIP(6));
        wxStaticText *h = new wxStaticText(detail, wxID_ANY, heading);
        h->SetFont(h->GetFont().Bold());
        s->Add(h, 0, wxBOTTOM, FromDIP(6));
        /* A setting the tree shows (a game port jumper) redraws it; the multi-I/O card's page tells about its
           jumpers too. */
        s->Add(new DeviceConfigPanel(detail, device, device_changes,
                                     [this, device]() { Refresh(device == &multiio_device); }),
               0, wxEXPAND | wxBOTTOM, FromDIP(8));
}

void ConfigDialog::ShowDetail() {
        detail->Freeze();
        detail->DestroyChildren();
        wxBoxSizer *outer = new wxBoxSizer(wxVERTICAL);
        wxBoxSizer *s = new wxBoxSizer(wxVERTICAL);
        outer->Add(s, 1, wxEXPAND | wxALL, FromDIP(12));

        int kind = -1, index = 0;
        sscanf(selected_key.mb_str(), "%d:%d", &kind, &index);
        if (model < 0 && kind != NODE_MACHINE)
                kind = NODE_BOARD;
        switch (kind) {
        case NODE_MACHINE:
                ShowMachine(s);
                break;
        case NODE_BOARD:
                ShowBoard(s);
                break;
        case NODE_INT_VIDEO:
                ShowIntVideo(s);
                break;
        case NODE_INT_FLOPPY:
                ShowIntFloppy(s);
                break;
        case NODE_FLOPPY:
                ShowFloppy(s, index);
                break;
        case NODE_INT_IDE:
                ShowIntIde(s);
                break;
        case NODE_SLOT:
                ShowSlot(s, index);
                break;
        case NODE_CARD:
                ShowCard(s, (Category)index);
                break;
        case NODE_DRIVE:
                ShowDrive(s, index);
                break;
        case NODE_UNPLACED:
                ShowUnplaced(s);
                break;
        case NODE_PORTS:
                ShowPort(s, index);
                break;
        case NODE_TAPE:
                ShowTape(s);
                break;
        case NODE_CD_AUDIO:
                ShowCdAudio(s);
                break;
        case NODE_MOUSE:
                ShowMouse(s);
                break;
        case NODE_JOYSTICK:
                ShowJoystick(s, index);
                break;
        case NODE_SERIAL:
                ShowSerial(s, index);
                break;
        case NODE_KBD_PORTS:
                ShowKeyboardPort(s, index);
                break;
        case NODE_FILES:
                ShowFiles(s);
                break;
        default:
                break;
        }
        LimitChoiceWidths(detail);
        detail->SetSizer(outer, true);
        detail->FitInside();
        detail->Layout();
        detail->Scroll(0, 0);
        detail->Thaw();
}

void ConfigDialog::ShowMachine(wxSizer *s) {
        AddTitle(s, "Machine");
        if (model < 0) {
                AddText(s, "A machine is built around its motherboard: choose one first, under Motherboard.");
                return;
        }
        CPU *c = &models[model]->cpu[cpu_manu].cpus[cpu_index];
        wxString summary = wxString::Format("Motherboard: %s\nCPU: %s %s\nMemory: %s", from_trw ? limits.board : wxString(models[model]->name),
                                            models[model]->cpu[cpu_manu].name, c->name,
                                            mem >= 1024 && !(mem % 1024) ? wxString::Format("%d MB", mem / 1024)
                                                                         : wxString::Format("%d KB", mem));
        AddText(s, summary);
        s->Add(new wxStaticLine(detail), 0, wxEXPAND | wxTOP | wxBOTTOM, FromDIP(6));

        wxCheckBox *sync_box = new wxCheckBox(detail, wxID_ANY, "Synchronize time to host clock");
        sync_box->SetValue(sync);
        sync_box->Bind(wxEVT_CHECKBOX, [this, sync_box](wxCommandEvent &) { sync = sync_box->GetValue(); });
        s->Add(sync_box, 0, wxBOTTOM, FromDIP(8));

        wxCheckBox *sounds = new wxCheckBox(detail, wxID_ANY, "Drive sounds (floppy, hard disk, CD/DVD)");
        sounds->SetValue(drive_sounds);
        sounds->Bind(wxEVT_CHECKBOX, [this, sounds](wxCommandEvent &) { drive_sounds = sounds->GetValue(); });
        s->Add(sounds, 0, wxBOTTOM, FromDIP(8));
        AddDeviceSettings(s, &drivesnd_device, "Drive sounds");
}

void ConfigDialog::ShowBoard(wxSizer *s) {
        AddTitle(s, "Motherboard");
        wxBoxSizer *choose = new wxBoxSizer(wxHORIZONTAL);
        wxButton *known = new wxButton(detail, wxID_ANY, model < 0 ? "Choose a motherboard..." : "Change motherboard...");
        wxButton *trw = new wxButton(detail, wxID_ANY, "Search The Retro Web...");
        known->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { CallAfter([this]() { ChooseKnownBoard(); }); });
        trw->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { CallAfter([this]() { ChooseTrwBoard(); }); });
        choose->Add(known, 0, wxRIGHT, FromDIP(6));
        choose->Add(trw, 0);

        if (model < 0) {
                AddText(s, "This machine has no motherboard yet. A machine is built around its motherboard: it sets "
                           "the CPUs, the memory, what is built in and the expansion slots for cards.\n\n"
                           "Choose one MetaPC emulates, or search a real board on The Retro Web: MetaPC checks whether "
                           "it can emulate it.");
                s->Add(choose, 0, wxTOP, FromDIP(4));
                return;
        }

        wxFlexGridSizer *grid = new wxFlexGridSizer(0, 2, FromDIP(6), FromDIP(8));
        grid->AddGrowableCol(1);
        auto label = [this, grid](const wxString &text) {
                grid->Add(new wxStaticText(detail, wxID_ANY, text), 0, wxALIGN_CENTER_VERTICAL);
        };

        if (from_trw) {
                AddText(s, limits.board);
                wxHyperlinkCtrl *link = new wxHyperlinkCtrl(detail, wxID_ANY, "Its page on The Retro Web", limits.url);
                s->Add(link, 0, wxBOTTOM, FromDIP(4));
                AddText(s, wxString("Emulated with: ") + models[model]->name, true);
        } else
                AddText(s, models[model]->name);
        s->Add(choose, 0, wxBOTTOM, FromDIP(8));

        auto slots_text = [this]() {
                wxString slots;
                std::map<int, int> count;
                for (int bus : layout.slots)
                        count[bus]++;
                for (const auto &kv : count)
                        slots += wxString::Format("%s%d x %s", slots.empty() ? "" : ", ", kv.second, board_bus_name(kv.first));
                return "Expansion slots: " + (slots.empty() ? wxString("none") : slots);
        };
        wxStaticText *slots_line = AddText(s, slots_text(), true);
        if (layout.backplane)
                AddText(s, "This board's slots are on a backplane or a riser card: choose below how many it has.", true);
        else if (!layout.known)
                AddText(s, "The real board's slots are not known: these are usual for its kind of board.", true);
        s->Add(new wxStaticLine(detail), 0, wxEXPAND | wxTOP | wxBOTTOM, FromDIP(6));

        /* BIOS: the model's own ROM set, an image from the library, or the user's own files. */
        label("BIOS:");
        wxChoice *bios = new wxChoice(detail, wxID_ANY);
        grid->Add(bios, 1, wxEXPAND);
        std::vector<wxString> paths;
        int own_item = -1, custom_item, own_pick_item;
        if (romspresent[models[model]->id]) {
                bios->Append(wxString("Default: the ROM set of ") + models[model]->name);
                paths.push_back(wxString());
        } else if (own_rom_model != model || own_rom_files.empty()) {
                bios->Append("Not installed: choose its ROM files or a BIOS image below");
                paths.push_back(wxString());
        }
        /* The board's own BIOS files from The Retro Web, as when it was chosen */
        std::vector<int> trw_items; /* choice item -> trw_board.bios index, or -1 */
        std::vector<wxString> trw_paths;
        bool trw_list = from_trw && limits.active && model == limits.model && trw_model_bios_size(model) != 0;
        if (trw_list && trw_board.Url() != limits.url && !trw_cached_board(limits.url, trw_board))
                trw_board = TrwBoard();
        if (trw_list && trw_board.title.empty() && !trw_board_fetching && trw_board_error.empty()) {
                trw_board_fetching = true;
                trw_fetch_board(this, limits.url, [this](bool ok, const TrwBoard &b, const wxString &error) {
                        trw_board_fetching = false;
                        if (ok)
                                trw_board = b;
                        else
                                trw_board_error = error.empty() ? wxString("The board's page could not be read.") : error;
                        Refresh(true);
                });
        }
        if (trw_list) {
                TrwCheck check = trw_check_board(trw_board, -1);
                bool usable = (check.verdict == TRW_EXACT || check.verdict == TRW_COMPATIBLE) && check.model == model;
                for (size_t i = 0; i < trw_board.bios.size(); i++) {
                        wxString label = "The Retro Web: " + trw_bios_label(trw_board.bios[i]);
                        label += usable ? " [compatible]" : " [other hardware: may not start]";
                        if ((int)i == trw_bios_fetching)
                                label += " - downloading...";
                        trw_items.push_back((int)i);
                        trw_paths.push_back(trw_downloaded_bios(trw_board, (int)i));
                        bios->Append(label);
                        paths.push_back(trw_paths.back());
                }
                if (trw_board_fetching || !trw_board_error.empty()) {
                        bios->Append(trw_board_fetching ? "The Retro Web: reading the board's BIOS files..."
                                                        : "The Retro Web: " + trw_board_error);
                        trw_items.push_back(-1);
                        trw_paths.push_back(wxString());
                        paths.push_back(wxString());
                }
        }
        int trw_first = (int)paths.size() - (int)trw_items.size();
        std::vector<wxString> files = bios_library_files(BiosSize());
        /* the configured file, unless the list has it already (written another way: / or \) */
        bool listed = false;
        for (wxString &f : files)
                if (!bios_path.empty() && wxFileName(f).SameAs(wxFileName(bios_path))) {
                        f = bios_path;
                        listed = true;
                }
        for (const wxString &p : trw_paths)
                if (!bios_path.empty() && !p.empty() && wxFileName(p).SameAs(wxFileName(bios_path)))
                        listed = true;
        if (!bios_path.empty() && !listed)
                files.insert(files.begin(), bios_path);
        for (const wxString &f : files) {
                bios->Append(wxString::Format("%s (%ld KB)", wxFileName(f).GetFullName(), custom_bios_file_size(f.mb_str()) / 1024));
                paths.push_back(f);
        }
        if (own_rom_model == model && !own_rom_files.empty()) {
                own_item = (int)paths.size();
                bios->Append(wxString::Format("Your own ROM files (%d chosen)", (int)own_rom_files.size()));
                paths.push_back(wxString());
        }
        custom_item = (int)paths.size();
        bios->Append("Custom: a BIOS file on this computer...");
        paths.push_back(wxString());
        own_pick_item = (int)paths.size();
        bios->Append("Custom: ROM files on this computer, one per chip...");
        paths.push_back(wxString());
        int sel = 0;
        for (int i = 0; i < custom_item; i++)
                if (i != own_item && !paths[i].empty() && !bios_path.empty() &&
                    (paths[i] == bios_path || wxFileName(paths[i]).SameAs(wxFileName(bios_path))))
                        sel = i;
        if (own_item >= 0 && use_own_roms)
                sel = own_item;
        bios->SetSelection(sel);
        bios->SetToolTip(paths[sel]);
        bios->Bind(wxEVT_CHOICE, [this, bios, paths, own_item, custom_item, own_pick_item, trw_first, trw_items](wxCommandEvent &) {
                int i = bios->GetSelection();
                int t = i - trw_first;
                if (t >= 0 && t < (int)trw_items.size() && paths[i].empty()) {
                        /* one of the board's files not downloaded yet: fetch it, then use it */
                        int index = trw_items[t];
                        if (index >= 0 && trw_bios_fetching < 0) {
                                trw_bios_fetching = index;
                                trw_fetch_bios(this, trw_board, index, BiosSize(),
                                               [this](bool ok, const wxString &path, const wxString &error) {
                                                       trw_bios_fetching = -1;
                                                       if (ok) {
                                                               bios_path = path;
                                                               use_own_roms = false;
                                                       } else
                                                               wx_messagebox(this, error + "\n\nChoose another BIOS for the board.",
                                                                             "Machine settings", wxOK | wxICON_WARNING);
                                                       Refresh(true);
                                               });
                        }
                        Refresh(true);
                        return;
                }
                if (i == own_pick_item) {
                        std::vector<std::pair<wxString, wxString>> chosen;
                        if (rom_probe_choose_files(this, model, chosen)) {
                                own_rom_files = chosen;
                                own_rom_model = model;
                                use_own_roms = true;
                                bios_path.clear();
                        }
                        Refresh(true);
                        return;
                }
                if (i == custom_item) {
                        wxString path;
                        if (bios_import_dialog(this, BiosSize(), path)) {
                                bios_path = path;
                                use_own_roms = false;
                        }
                        Refresh(true);
                        return;
                }
                use_own_roms = i == own_item;
                bios_path = i >= 0 && i < custom_item && i != own_item ? paths[i] : wxString();
                bios->SetToolTip(bios_path);
        });

        /* CPU */
        label("CPU type:");
        wxChoice *manu = new wxChoice(detail, wxID_ANY);
        grid->Add(manu, 1, wxEXPAND);
        for (int c = 0; c < 4 && models[model]->cpu[c].cpus != NULL; c++)
                manu->Append(models[model]->cpu[c].name);
        manu->SetSelection(cpu_manu);
        manu->Enable(manu->GetCount() > 1);
        manu->Bind(wxEVT_CHOICE, [this, manu](wxCommandEvent &) {
                cpu_manu = manu->GetSelection();
                ClampCpu();
                Refresh(true);
        });

        label("CPU:");
        wxChoice *cpu_choice = new wxChoice(detail, wxID_ANY);
        grid->Add(cpu_choice, 1, wxEXPAND);
        CPU *cpus = models[model]->cpu[cpu_manu].cpus;
        std::vector<int> cpu_list;
        /* A board from The Retro Web only takes CPUs for its bus speeds; if none fits, all are offered. */
        for (int pass = 0; pass < 2 && cpu_list.empty(); pass++)
                for (int c = 0; cpus[c].cpu_type != -1; c++)
                        if (pass || !from_trw || trw_cpu_fits(limits, &cpus[c]))
                                cpu_list.push_back(c);
        for (size_t i = 0; i < cpu_list.size(); i++) {
                cpu_choice->Append(cpus[cpu_list[i]].name);
                if (cpu_list[i] == cpu_index)
                        cpu_choice->SetSelection(i);
        }
        if (cpu_choice->GetSelection() == wxNOT_FOUND) {
                cpu_choice->SetSelection(0);
                cpu_index = cpu_list[0];
        }
        cpu_choice->Bind(wxEVT_CHOICE, [this, cpu_choice, cpu_list](wxCommandEvent &) {
                cpu_index = cpu_list[cpu_choice->GetSelection()];
                ClampCpu();
                Refresh(true);
        });

        label("FPU:");
        wxChoice *fpu_choice = new wxChoice(detail, wxID_ANY);
        grid->Add(fpu_choice, 1, wxEXPAND);
        int fpus = 0;
        for (; fpu_get_name_from_index(model, cpu_manu, cpu_index, fpus); fpus++) {
                fpu_choice->Append(fpu_get_name_from_index(model, cpu_manu, cpu_index, fpus));
                if (fpu_get_type_from_index(model, cpu_manu, cpu_index, fpus) == fpu)
                        fpu_choice->SetSelection(fpus);
        }
        if (fpu_choice->GetSelection() == wxNOT_FOUND && fpus)
                fpu_choice->SetSelection(0);
        fpu_choice->Enable(fpus > 1);
        fpu_choice->Bind(wxEVT_CHOICE, [this, fpu_choice](wxCommandEvent &) {
                fpu = fpu_get_type_from_index(model, cpu_manu, cpu_index, fpu_choice->GetSelection());
        });

        CPU *cur = &cpus[cpu_index];
        label("Waitstates:");
        wxChoice *ws = new wxChoice(detail, wxID_ANY);
        grid->Add(ws, 1, wxEXPAND);
        for (int c = 0; c < ARRAY_SIZE(wait_states); c++)
                ws->Append(wait_states[c]);
        ws->SetSelection(waitstates >= 0 && waitstates < ARRAY_SIZE(wait_states) ? waitstates : 0);
        ws->Enable(cur->cpu_type >= CPU_286 && cur->cpu_type <= CPU_386DX);
        ws->Bind(wxEVT_CHOICE, [this, ws](wxCommandEvent &) { waitstates = ws->GetSelection(); });

        /* Chips the board can have in place of its own, for the BIOS of a real board that had them. */
        static const char *part_labels[BOARD_PART_KINDS] = {"Super I/O:", "BIOS flash chip:"};
        static const char *part_tips[BOARD_PART_KINDS] = {
                "The chip with the floppy controller and the serial and parallel ports. A BIOS only sets up "
                "the one its board had: with another, it finds no floppy drive, serial or parallel ports.",
                "The chip the BIOS is stored in. A BIOS that does not know it says \"Unknown Flash Type\" and "
                "cannot save its Plug and Play (ESCD) and DMI data: choose the one its board had."};
        const char *model_name = models[model]->internal_name;
        for (int k = 0; k < BOARD_PART_KINDS; k++) {
                int n = board_part_count(model_name, k);
                if (!n)
                        continue;
                label(part_labels[k]);
                wxChoice *part = new wxChoice(detail, wxID_ANY);
                grid->Add(part, 1, wxEXPAND);
                for (int i = 0; i < n; i++)
                        part->Append(wxString(board_part_get(model_name, k, i)->name) +
                                     (i ? wxString() : wxString(" (") + models[model]->name + "'s own)"));
                part->SetSelection(board_part_find(model_name, k, board_parts[k].mb_str()));
                part->SetToolTip(part_tips[k]);
                part->Bind(wxEVT_CHOICE, [this, part, model_name, k](wxCommandEvent &) {
                        int i = part->GetSelection();
                        board_parts[k] = i > 0 ? wxString(board_part_get(model_name, k, i)->internal_name) : wxString();
                });
        }

        grid->AddSpacer(0);
        wxCheckBox *dyn = new wxCheckBox(detail, wxID_ANY, "Dynamic recompiler");
        dyn->SetValue(dynarec);
        dyn->Enable((cur->cpu_flags & CPU_SUPPORTS_DYNAREC) && !(cur->cpu_flags & CPU_REQUIRES_DYNAREC));
        dyn->Bind(wxEVT_CHECKBOX, [this, dyn](wxCommandEvent &) { dynarec = dyn->GetValue(); });
        grid->Add(dyn, 0);

        /* Memory */
        label("Memory:");
        wxBoxSizer *mem_row = new wxBoxSizer(wxHORIZONTAL);
        bool in_mb = memory_in_mb(model);
        int unit = in_mb ? 1024 : 1;
        wxSpinCtrl *spin = new wxSpinCtrl(detail, wxID_ANY);
        spin->SetRange(models[model]->min_ram, MaxMemory() / unit);
        spin->SetIncrement(models[model]->ram_granularity);
        spin->SetValue(mem / unit);
        mem_row->Add(spin, 0);
        mem_row->Add(new wxStaticText(detail, wxID_ANY, in_mb ? "MB" : "KB"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
        grid->Add(mem_row, 0);
        auto mem_changed = [this, spin, unit]() {
                mem = spin->GetValue() * unit;
                int gran = models[model]->ram_granularity * unit;
                mem &= ~(gran - 1);
        };
        spin->Bind(wxEVT_SPINCTRL, [mem_changed](wxSpinEvent &) { mem_changed(); });
        spin->Bind(wxEVT_TEXT, [mem_changed](wxCommandEvent &) { mem_changed(); });

        /* The slots of the backplane or riser card */
        const char *slot_labels[2] = {"ISA slots:", "PCI slots:"};
        const int slot_buses[2] = {BOARD_BUS_ISA16, BOARD_BUS_PCI};
        for (int k = 0; k < 2; k++) {
                int max = board_backplane_max(layout, slot_buses[k], model_name, Class());
                if (!max)
                        continue;
                label(slot_labels[k]);
                wxChoice *number = new wxChoice(detail, wxID_ANY);
                for (int i = 0; i <= max; i++)
                        number->Append(wxString::Format("%d", i));
                number->SetSelection(board_slot_count(layout, slot_buses[k]));
                number->SetToolTip("The board plugs into a backplane, or takes a riser card, which has the slots for the "
                                   "other cards.");
                grid->Add(number, 0);
                number->Bind(wxEVT_CHOICE, [this, number, k, slots_line, slots_text](wxCommandEvent &) {
                        int isa = board_slot_count(layout, BOARD_BUS_ISA16), pci = board_slot_count(layout, BOARD_BUS_PCI);
                        SetBackplane(k ? isa : number->GetSelection(), k ? number->GetSelection() : pci);
                        slots_line->SetLabel(slots_text());
                        Refresh(false);
                });
        }

        s->Add(grid, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
        AddDeviceSettings(s, model_getdevice(model), "Board settings");
}

void ConfigDialog::ShowIntVideo(wxSizer *s) {
        AddTitle(s, "Video (integrated)");
        if (model_has_fixed_gfx(model)) {
                AddText(s, "This board's video is built in and is always used.");
        } else {
                AddText(s, "This board has video built in. It can be turned off to use a video card in a slot instead.");
                wxCheckBox *use = new wxCheckBox(detail, wxID_ANY, "Use the built-in video");
                use->SetValue(gfx == GFX_BUILTIN);
                s->Add(use, 0, wxBOTTOM, FromDIP(8));
                use->Bind(wxEVT_CHECKBOX, [this, use](wxCommandEvent &) {
                        if (use->GetValue()) {
                                if (CardPresent(CAT_VIDEO)) {
                                        Card card = CurrentCard(CAT_VIDEO);
                                        if (wx_messagebox(this,
                                                          "MetaPC emulates one video adapter per machine.\n\nTake out " + card.name + "?",
                                                          "Machine settings", wxYES_NO | wxICON_QUESTION) != wxYES) {
                                                use->SetValue(false);
                                                return;
                                        }
                                }
                                slot_of[CAT_VIDEO] = -1;
                                gfx = GFX_BUILTIN;
                        } else
                                gfx = NO_VIDEO;
                        Refresh(true);
                });
                if (gfx != GFX_BUILTIN)
                        AddText(s, CardPresent(CAT_VIDEO) ? "The video card " + CurrentCard(CAT_VIDEO).name + " is used instead."
                                                          : wxString("Put a video card in a slot: the machine has no video now."),
                                true);
        }
        if (gfx == GFX_BUILTIN)
                AddDeviceSettings(s, VideoDevice());
}

void ConfigDialog::ShowIntFloppy(wxSizer *s) {
        AddTitle(s, "Floppy controller (integrated)");
        AddText(s, "Two floppy drives, A: and B:. Choose each drive under this item.");
}

void ConfigDialog::ShowFloppy(wxSizer *s, int drive) {
        AddTitle(s, wxString::Format("Floppy drive %c:", 'A' + drive));
        wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(new wxStaticText(detail, wxID_ANY, "Type:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
        wxChoice *type = new wxChoice(detail, wxID_ANY);
        for (int c = 0; c < ARRAY_SIZE(floppy_types); c++)
                type->Append(floppy_types[c]);
        type->SetSelection(fdd_type[drive]);
        type->Bind(wxEVT_CHOICE, [this, type, drive](wxCommandEvent &) {
                fdd_type[drive] = type->GetSelection();
                Refresh(false);
        });
        row->Add(type, 1);
        s->Add(row, 0, wxEXPAND);
}

void ConfigDialog::ShowIntIde(wxSizer *s) {
        AddTitle(s, "IDE controller (integrated)");
        AddText(s, "Primary and secondary channels, a master and a slave drive on each: up to four hard disks, "
                   "CD-ROM or Zip drives.");
        if (CardPresent(CAT_STORAGE))
                AddText(s, "While the storage card " + CurrentCard(CAT_STORAGE).name +
                                   " is in the machine, the drives are set up under it.",
                        true);
}

void ConfigDialog::ShowSlot(wxSizer *s, int slot) {
        AddTitle(s, SlotName(slot));
        int bus = layout.slots[slot];
        wxString takes;
        switch (bus) {
        case BOARD_BUS_ISA8:
                takes = BoardIsAt() ? "8-bit ISA cards, and 16-bit cards that can run 8 bits wide." : "8-bit ISA cards.";
                break;
        case BOARD_BUS_ISA16:
                takes = "8-bit and 16-bit ISA cards.";
                break;
        case BOARD_BUS_EISA:
                takes = "EISA cards, and 8-bit and 16-bit ISA cards.";
                break;
        case BOARD_BUS_VLB:
                takes = "VESA local bus cards, and 8-bit and 16-bit ISA cards.";
                break;
        case BOARD_BUS_PCI:
                takes = "PCI cards.";
                break;
        case BOARD_BUS_AGP:
                takes = "AGP cards.";
                break;
        case BOARD_BUS_MCA:
                takes = "Micro Channel cards.";
                break;
        }
        AddText(s, "Takes " + takes, true);

        int in = CardInSlot(slot);
        if (in >= 0) {
                wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
                wxStaticText *t = new wxStaticText(detail, wxID_ANY, "Card in this slot: " + CurrentCard((Category)in).name);
                t->SetFont(t->GetFont().Bold());
                row->Add(t, 1, wxALIGN_CENTER_VERTICAL);
                wxButton *remove = new wxButton(detail, wxID_ANY, "Take out");
                remove->Bind(wxEVT_BUTTON, [this, in](wxCommandEvent &) {
                        RemoveCard((Category)in);
                        Refresh(true);
                });
                row->Add(remove, 0, wxLEFT, FromDIP(8));
                s->Add(row, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
        } else
                AddText(s, "This slot is empty.");

        s->Add(new wxStaticLine(detail), 0, wxEXPAND | wxTOP | wxBOTTOM, FromDIP(6));
        wxStaticText *h = new wxStaticText(detail, wxID_ANY, in >= 0 ? "Put another card in this slot:" : "Put a card in this slot:");
        h->SetFont(h->GetFont().Bold());
        s->Add(h, 0, wxBOTTOM, FromDIP(6));

        std::vector<Card> fitting;
        for (const Card &c : AllCards())
                if (Fits(c, slot))
                        fitting.push_back(c);
        std::stable_sort(fitting.begin(), fitting.end(), [](const Card &a, const Card &b) {
                return a.cat != b.cat ? a.cat < b.cat : a.name.CmpNoCase(b.name) < 0;
        });

        wxChoice *kind = new wxChoice(detail, wxID_ANY);
        std::vector<int> kinds;
        kind->Append("All kinds");
        kinds.push_back(-1);
        for (int c = 0; c < CAT_COUNT; c++) {
                wxString name = CategoryName((Category)c);
                bool any = false;
                for (const Card &f : fitting)
                        any |= f.cat == c;
                if (any && kind->FindString(name) == wxNOT_FOUND) {
                        kind->Append(name);
                        kinds.push_back(c);
                }
        }
        kind->SetSelection(0);
        s->Add(kind, 0, wxBOTTOM, FromDIP(6));

        wxListBox *list = new wxListBox(detail, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(-1, 220)));
        s->Add(list, 0, wxEXPAND | wxBOTTOM, FromDIP(6));
        auto shown = std::make_shared<std::vector<Card>>();
        auto fill = [this, kind, list, fitting, shown, kinds]() {
                list->Clear();
                shown->clear();
                int k = kinds[kind->GetSelection() < 0 ? 0 : kind->GetSelection()];
                wxString kname = k >= 0 ? CategoryName((Category)k) : wxString();
                for (const Card &c : fitting) {
                        if (k >= 0 && CategoryName(c.cat) != kname)
                                continue;
                        wxString text = CategoryName(c.cat) + ": " + c.name;
                        if (CardPresent(c.cat) && CurrentCard(c.cat).id == c.id)
                                text += slot_of[c.cat] >= 0 ? "   (in " + SlotName(slot_of[c.cat]) + ")" : wxString("   (in the machine)");
                        list->Append(text);
                        shown->push_back(c);
                }
        };
        fill();
        kind->Bind(wxEVT_CHOICE, [fill](wxCommandEvent &) { fill(); });

        wxButton *put = new wxButton(detail, wxID_ANY, "Put in this slot");
        put->Enable(false);
        s->Add(put, 0, wxALIGN_RIGHT);
        list->Bind(wxEVT_LISTBOX, [put, list](wxCommandEvent &) { put->Enable(list->GetSelection() != wxNOT_FOUND); });
        auto do_put = [this, list, shown, slot]() {
                int i = list->GetSelection();
                if (i == wxNOT_FOUND || i >= (int)shown->size())
                        return;
                Card c = (*shown)[i];
                CallAfter([this, slot, c]() { InsertCard(slot, c); });
        };
        put->Bind(wxEVT_BUTTON, [do_put](wxCommandEvent &) { do_put(); });
        list->Bind(wxEVT_LISTBOX_DCLICK, [do_put](wxCommandEvent &) { do_put(); });
}

void ConfigDialog::ShowCard(wxSizer *s, Category cat) {
        Card card = CurrentCard(cat);
        AddTitle(s, card.name);
        wxString buses;
        for (int bus = BOARD_BUS_ISA8; bus <= BOARD_BUS_MCA; bus <<= 1)
                if (card.buses & bus)
                        buses += wxString(buses.empty() ? "" : " / ") + board_bus_name(bus);
        AddText(s, CategoryName(cat) + (buses.empty() ? wxString() : " card for " + buses + " slots"), true);
        bool several = card.buses && (card.buses & (card.buses - 1));
        if (several && slot_of[cat] >= 0)
                AddText(s, wxString::Format("Sold for several buses: MetaPC emulates its %s version, for this slot.",
                                            board_bus_name(board_card_bus_in_slot(card.buses, layout.slots[slot_of[cat]]))),
                        true);

        /* The slot: the card can move to another free slot it fits. */
        wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(new wxStaticText(detail, wxID_ANY, "Slot:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
        wxChoice *slot = new wxChoice(detail, wxID_ANY);
        std::vector<int> slots;
        if (slot_of[cat] < 0) {
                slot->Append("None: no free slot fits it");
                slots.push_back(-1);
        }
        for (int i = 0; i < (int)layout.slots.size(); i++) {
                int other = CardInSlot(i);
                if (i != slot_of[cat] && (other >= 0 || !Fits(card, i)))
                        continue;
                slot->Append(SlotName(i));
                slots.push_back(i);
        }
        for (size_t i = 0; i < slots.size(); i++)
                if (slots[i] == slot_of[cat])
                        slot->SetSelection(i);
        slot->Bind(wxEVT_CHOICE, [this, slot, slots, cat](wxCommandEvent &) {
                int to = slots[slot->GetSelection()];
                if (to < 0)
                        return;
                slot_of[cat] = to;
                Refresh(false);
        });
        row->Add(slot, 1, wxRIGHT, FromDIP(8));
        wxButton *remove = new wxButton(detail, wxID_ANY, "Take out");
        remove->Bind(wxEVT_BUTTON, [this, cat](wxCommandEvent &) {
                int was = slot_of[cat];
                RemoveCard(cat);
                selected_key = was >= 0 ? Key(NODE_SLOT, was) : Key(NODE_BOARD, 0);
                Refresh(true);
        });
        row->Add(remove, 0);
        s->Add(row, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
        if (slot_of[cat] < 0)
                AddText(s, "This card has no slot: the board has no free slot it fits. MetaPC still emulates it; take "
                           "out another card to make room, or take this one out.",
                        true);
        if (!card.device && cat != CAT_CMS && cat != CAT_GUS && cat != CAT_SSI && cat != CAT_VOODOO)
                AddText(s, "This board cannot take this card: take it out.", true);
        if (cat == CAT_IO) {
                wxString notes = IoCardNotes();
                if (!notes.empty())
                        AddText(s, notes, true);
        }

        if (cat == CAT_VIDEO) {
                wxBoxSizer *speed_row = new wxBoxSizer(wxHORIZONTAL);
                speed_row->Add(new wxStaticText(detail, wxID_ANY, "Speed:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
                wxChoice *speed = new wxChoice(detail, wxID_ANY);
                for (int c = 0; c < ARRAY_SIZE(video_speeds); c++)
                        speed->Append(video_speeds[c]);
                speed->SetSelection(video_speed_sel >= 0 && video_speed_sel < ARRAY_SIZE(video_speeds) ? video_speed_sel : 0);
                speed->Bind(wxEVT_CHOICE, [this, speed](wxCommandEvent &) { video_speed_sel = speed->GetSelection(); });
                speed_row->Add(speed, 1);
                s->Add(speed_row, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
                AddDeviceSettings(s, VideoDevice());
                return;
        }
#ifdef USE_NETWORKING
        if (cat == CAT_NETWORK) {
                wxBoxSizer *mac_row = new wxBoxSizer(wxHORIZONTAL);
                mac_row->Add(new wxStaticText(detail, wxID_ANY, "MAC address:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
                wxTextCtrl *mac = new wxTextCtrl(detail, wxID_ANY, macaddr);
                mac->SetHint("default");
                mac->Bind(wxEVT_TEXT, [this, mac](wxCommandEvent &) { macaddr = mac->GetValue(); });
                mac_row->Add(mac, 1, wxRIGHT, FromDIP(8));
                wxButton *random = new wxButton(detail, wxID_ANY, "Random");
                random->Bind(wxEVT_BUTTON, [this, mac](wxCommandEvent &) {
                        std::random_device rd;
                        std::mt19937 gen(rd());
                        std::uniform_int_distribution<int> dist(0, 255);
                        unsigned char m[6];
                        for (int c = 0; c < 6; c++)
                                m[c] = dist(gen);
                        /* Unicast, locally administered: never clashes with a real vendor's address. */
                        m[0] = (m[0] & 0xfc) | 0x02;
                        mac->SetValue(wxString::Format("%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]));
                });
                mac_row->Add(random, 0);
                s->Add(mac_row, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
        }
#endif
        if (cat == CAT_STORAGE)
                AddText(s, "Its drives are listed under it.", true);
        AddDeviceSettings(s, card.device);
}

void ConfigDialog::ShowUnplaced(wxSizer *s) {
        AddTitle(s, "Cards without a slot");
        AddText(s, "The board has no free slot these cards fit. MetaPC still emulates them, as before; take out cards "
                   "to make room, or take these out.");
}

void ConfigDialog::ShowDrive(wxSizer *s, int drive) {
        AddTitle(s, DriveName(drive));
        bool mfm = StorageIsMfm();
        /* 0 none, 1 hard disk, 2 CD-ROM, 3 Zip. An MFM controller takes only hard disks. */
        enum { DRIVE_NONE, DRIVE_HD, DRIVE_CD, DRIVE_ZIP };
        int type = (!mfm && drive == cdrom_channel)                  ? DRIVE_CD
                   : (!mfm && drive == zip_channel)                  ? DRIVE_ZIP
                   : (mfm || !drives[drive].fn.empty() || hd_chosen[drive]) ? DRIVE_HD
                                                                     : DRIVE_NONE;

        wxFlexGridSizer *grid = new wxFlexGridSizer(0, 2, FromDIP(6), FromDIP(8));
        grid->AddGrowableCol(1);
        grid->Add(new wxStaticText(detail, wxID_ANY, "Type:"), 0, wxALIGN_CENTER_VERTICAL);
        wxChoice *type_choice = new wxChoice(detail, wxID_ANY);
        type_choice->Append("None");
        type_choice->Append("Hard disk");
        type_choice->Append("CD-ROM");
        type_choice->Append("Iomega Zip");
        type_choice->SetSelection(type);
        type_choice->Enable(!mfm);
        type_choice->Bind(wxEVT_CHOICE, [this, type_choice, drive](wxCommandEvent &) {
                int sel = type_choice->GetSelection();
                if (cdrom_channel == drive && sel != DRIVE_CD)
                        cdrom_channel = -1;
                if (zip_channel == drive && sel != DRIVE_ZIP)
                        zip_channel = -1;
                hd_chosen[drive] = sel == DRIVE_HD;
                switch (sel) {
                case DRIVE_NONE:
                        if (!drives[drive].fn.empty()) {
                                drives[drive] = {0, 0, 0, wxString()};
                                hd_changed = true;
                        }
                        break;
                case DRIVE_CD:
                        cdrom_channel = drive;
                        break;
                case DRIVE_ZIP:
                        zip_channel = drive;
                        break;
                }
                Refresh(true);
        });
        grid->Add(type_choice, 1, wxEXPAND);

        if (type == DRIVE_NONE) {
                s->Add(grid, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
                AddText(s, "No drive is connected here.", true);
                return;
        }
        if (type == DRIVE_CD) {
                /* One CD-ROM drive per machine: its model and speed. */
                grid->Add(new wxStaticText(detail, wxID_ANY, "Model:"), 0, wxALIGN_CENTER_VERTICAL);
                wxChoice *cd = new wxChoice(detail, wxID_ANY);
                std::vector<int> cd_list;
                for (int c = 0; c < MAX_CD_MODEL; c++) {
                        int interfaces = cd_get_model_interfaces(c);
                        if (interfaces == CD_MODEL_INTERFACE_ALL || (interfaces == CD_MODEL_INTERFACE_IDE && StorageIsIde()) ||
                            (interfaces == CD_MODEL_INTERFACE_SCSI && StorageIsScsi())) {
                                cd->Append(cd_get_model(c));
                                if (c == cd_model)
                                        cd->SetSelection(cd_list.size());
                                cd_list.push_back(c);
                        }
                }
                if (cd->GetSelection() == wxNOT_FOUND && !cd_list.empty()) {
                        cd->SetSelection(0);
                        cd_model = cd_list[0];
                }
                cd->Bind(wxEVT_CHOICE, [this, cd, cd_list](wxCommandEvent &) {
                        cd_model = cd_list[cd->GetSelection()];
                        Refresh(true);
                });
                grid->Add(cd, 1, wxEXPAND);

                grid->Add(new wxStaticText(detail, wxID_ANY, "Speed:"), 0, wxALIGN_CENTER_VERTICAL);
                wxChoice *speed = new wxChoice(detail, wxID_ANY);
                int fixed = cd_get_model_speed(cd_model);
                std::vector<int> speeds;
                for (int c = 0;; c++) {
                        int v = cd_get_speed(c);
                        speed->Append(wxString::Format("%iX", v));
                        if (v == (fixed != -1 ? fixed : cd_speed))
                                speed->SetSelection(c);
                        speeds.push_back(v);
                        if (v >= MAX_CD_SPEED)
                                break;
                }
                if (speed->GetSelection() == wxNOT_FOUND)
                        speed->SetSelection(0);
                speed->Enable(fixed == -1);
                speed->Bind(wxEVT_CHOICE, [this, speed, speeds](wxCommandEvent &) { cd_speed = speeds[speed->GetSelection()]; });
                grid->Add(speed, 1, wxEXPAND);
                s->Add(grid, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
                if (cd_get_model_write_speed(cd_model)) {
                        wxCheckBox *pacing = new wxCheckBox(
                                detail, wxID_ANY,
                                cd_get_model_dvd_write_speed(cd_model)
                                        ? wxString::Format("Burn at the drive's write speed (CD %iX, DVD %iX); else burning "
                                                           "takes no time",
                                                           cd_get_model_write_speed(cd_model),
                                                           cd_get_model_dvd_write_speed(cd_model))
                                        : wxString::Format("Burn at the drive's write speed (%iX); else burning takes no time",
                                                           cd_get_model_write_speed(cd_model)));
                        pacing->SetValue(cd_write_pacing);
                        pacing->Bind(wxEVT_CHECKBOX, [this, pacing](wxCommandEvent &) { cd_write_pacing = pacing->GetValue(); });
                        s->Add(pacing, 0, wxBOTTOM, FromDIP(8));
                        AddText(s,
                                cd_get_model_dvd_write_speed(cd_model)
                                        ? wxString("A DVD recorder burns blank CD-R, CD-RW, DVD-R, DVD-RW, DVD+R and DVD+RW ") +
                                                  (cd_get_model_dl_write_speed(cd_model) ? "(and dual layer) " : "") +
                                                  "images (CD-ROM menu, Insert blank CD-R/CD-RW/DVD). CDs can hold data and "
                                                  "audio; a closed disc of one data track is a plain ISO image, any other has a "
                                                  "CUE sheet and a BIN file. DVDs are data discs, always in an ISO image, with a "
                                                  "CUE sheet when they have several sessions; a DVD+RW is formatted by the "
                                                  "machine and written anywhere."
                                        : wxString("A recorder burns blank CD-R and CD-RW images (CD-ROM menu, Insert blank "
                                                   "CD-R/CD-RW), with data and audio. A closed disc of one data track is a "
                                                   "plain ISO image, any other has a CUE sheet and a BIN file."),
                                true);
                }
                AddText(s, "The disc goes in from the machine's window, while it runs.", true);
                return;
        }
        if (type == DRIVE_ZIP) {
                s->Add(grid, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
                AddText(s, "The disk goes in from the machine's window, while it runs.", true);
                return;
        }

        grid->Add(new wxStaticText(detail, wxID_ANY, "File:"), 0, wxALIGN_CENTER_VERTICAL);
        wxTextCtrl *fn = new wxTextCtrl(detail, wxID_ANY, drives[drive].fn, wxDefaultPosition, wxDefaultSize, wxTE_READONLY);
        grid->Add(fn, 1, wxEXPAND);
        grid->AddSpacer(0);
        wxBoxSizer *buttons = new wxBoxSizer(wxHORIZONTAL);
        wxButton *create = new wxButton(detail, wxID_ANY, "New...");
        wxButton *file = new wxButton(detail, wxID_ANY, "File...");
        wxButton *host = new wxButton(detail, wxID_ANY, "CompactFlash...");
        wxButton *eject = new wxButton(detail, wxID_ANY, "Eject");
        create->Bind(wxEVT_BUTTON, [this, drive](wxCommandEvent &) { CallAfter([this, drive]() { DriveNew(drive); }); });
        file->Bind(wxEVT_BUTTON, [this, drive](wxCommandEvent &) { CallAfter([this, drive]() { DriveFile(drive); }); });
        host->Bind(wxEVT_BUTTON, [this, drive](wxCommandEvent &) { CallAfter([this, drive]() { DriveHostDisk(drive); }); });
        eject->Bind(wxEVT_BUTTON, [this, drive](wxCommandEvent &) {
                drives[drive] = {0, 0, 0, wxString()};
                hd_changed = true;
                Refresh(true);
        });
        buttons->Add(create, 0, wxRIGHT, FromDIP(4));
        buttons->Add(file, 0, wxRIGHT, FromDIP(4));
        buttons->Add(host, 0, wxRIGHT, FromDIP(4));
        buttons->Add(eject, 0);
        grid->Add(buttons, 0);
        s->Add(grid, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
        const Drive &d = drives[drive];
        if (!d.fn.empty())
                AddText(s,
                        wxString::Format("Cylinders: %d   Heads: %d   Sectors: %d   Size: %s", d.cyl, d.hpc, d.spt,
                                         HdGeometryDialog::SizeText(d.cyl, d.hpc, d.spt, "mb")),
                        true);
}

/* The parallel ports the board has (machine_lpt_ports): how many, and where each one is. */
int ConfigDialog::BoardLptPorts(uint16_t *addr) const {
        uint16_t a[LPT_PORTS];
        if (model < 0)
                return 0;
        int n = machine_lpt_ports(model, &io, addr ? addr : a, LPT_PORTS);
        return n < LPT_PORTS ? n : LPT_PORTS;
}

/* The machine's parallel ports: the board's, then the multi-I/O card's. */
int ConfigDialog::LptPorts(uint16_t *addr) const {
        uint16_t a[LPT_PORTS];
        if (!addr)
                addr = a;
        int n = BoardLptPorts(addr);
        if (multiio && CardSetting("parallel") && board_io_card_port(n, 0, LPT_PORTS) >= 0)
                addr[n++] = (uint16_t)CardSetting("parallel");
        return n;
}

/* What is wrong with the multi-I/O card's jumpers: ports at the board's addresses, ports MetaPC has
   no room for. */
wxString ConfigDialog::IoCardNotes() const {
        wxString notes;
        auto note = [&](const wxString &text) { notes += (notes.empty() ? "" : "\n") + text; };
        uint16_t board_serial[SERIAL_PORTS] = {0}, board_lpt[LPT_PORTS] = {0};
        int serial = BoardSerialPorts(board_serial), parallel = BoardLptPorts(board_lpt);
        static const char *const serial_keys[2] = {"serial1", "serial2"};
        static const char *const serial_names[2] = {"serial port A", "serial port B"};
        int on = 0;

        for (int k = 0; k < 2; k++) {
                uint16_t addr = (uint16_t)CardSetting(serial_keys[k]);
                if (!addr)
                        continue;
                if (board_io_card_port(serial, on++, SERIAL_PORTS) < 0) {
                        note(wxString::Format("The card's %s is not used: MetaPC emulates %d serial ports in a machine, "
                                              "and the motherboard has %d. Turn it off.",
                                              serial_names[k], SERIAL_PORTS, serial));
                        continue;
                }
                for (int n = 0; n < serial; n++)
                        if (board_serial[n] == addr)
                                note(wxString::Format("The card's %s is at %03Xh, as the motherboard's serial port %d: set "
                                                      "another address or turn it off.",
                                                      serial_names[k], addr, n + 1));
        }
        uint16_t addr = (uint16_t)CardSetting("parallel");
        if (addr) {
                if (board_io_card_port(parallel, 0, LPT_PORTS) < 0)
                        note(wxString::Format("The card's parallel port is not used: MetaPC emulates %d parallel ports in "
                                              "a machine, and the motherboard has %d. Turn it off.",
                                              LPT_PORTS, parallel));
                else
                        for (int n = 0; n < parallel; n++)
                                if (board_lpt[n] == addr)
                                        note(wxString::Format("The card's parallel port is at %03Xh, as the motherboard's "
                                                              "parallel port %d: set another address or turn it off.",
                                                              addr, n + 1));
        }
        if (CardSetting("gameport") && model >= 0 && machine_gameport(model, &io) == 0x200)
                note("The card's game port is at 200h, as the motherboard's: turn one of them off.");
        return notes;
}

int ConfigDialog::CardSetting(const char *name) const {
        for (device_config_t *c = multiio_device.config; c && c->type != -1; c++)
                if (!strcmp(c->name, name))
                        return device_changes.Get(&multiio_device, c);
        return 0;
}

void ConfigDialog::AddCardPorts(const wxTreeItemId &card, Category cat) {
        if (cat == CAT_SOUND)
                AddGamePort(card, 1);
        else if (cat == CAT_GUS)
                AddGamePort(card, 2);
        else if (cat == CAT_IO) {
                for (int n = BoardSerialPorts(); n < SerialPorts(); n++)
                        AddNode(card,
                                SerialName(n) + ": " +
                                        (MouseIsSerial() && mouse_port == n ? wxString(mouse_get_name(mouse)) : "None"),
                                ICON_PORT, NODE_SERIAL, n);
                for (int n = BoardLptPorts(); n < LptPorts(); n++)
                        AddNode(card, PortName(n) + ": " + lpt_device_get_name(lpt[n]), ICON_PORT, NODE_PORTS, n);
                AddGamePort(card, 3);
        }
}

/* A port by its connector, not by the LPT number the BIOS gives it: "Parallel port 1 (378h)". */
wxString ConfigDialog::PortName(int port) const {
        uint16_t addr[LPT_PORTS] = {0};
        LptPorts(addr);
        if (!addr[port])
                return wxString::Format("Parallel port %d", port + 1);
        return wxString::Format("Parallel port %d (%03Xh)", port + 1, addr[port]);
}

static wxString cassette_id(int port) {
        char id[32];
        lpt_cassette_input_id(port, id, sizeof(id));
        return id;
}

void ConfigDialog::ShowPort(wxSizer *s, int port) {
        uint16_t addr[LPT_PORTS] = {0};
        LptPorts(addr);
        AddTitle(s, PortName(port));
        if (port >= BoardLptPorts())
                AddText(s, wxString::Format("The parallel port of the multi-I/O card, at %03Xh: its \"Parallel port\" "
                                            "setting, a jumper on the card, sets the address or turns it off. When it "
                                            "starts, the BIOS gives the ports it finds their LPT numbers.",
                                            addr[port]));
        else if (addr[port])
                AddText(s, wxString::Format("A parallel port on the motherboard, at %03Xh. When it starts, the BIOS "
                                            "gives the ports it finds their LPT numbers, in the order it looks for them: "
                                            "the number is the BIOS's, not the connector's.",
                                            addr[port]));
        else
                AddText(s, "A parallel port of the motherboard's I/O chip: its address (378h, 278h or 3BCh) is set by "
                           "the BIOS, in its setup on most boards. When it starts, the BIOS gives the ports it finds "
                           "their LPT numbers, in the order it looks for them.");
        wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(new wxStaticText(detail, wxID_ANY, "Device:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
        wxChoice *dev = new wxChoice(detail, wxID_ANY);
        for (int c = 0; lpt_device_get_name(c); c++)
                dev->Append(lpt_device_get_name(c));
        dev->SetSelection(lpt[port]);
        dev->Bind(wxEVT_CHOICE, [this, dev, port](wxCommandEvent &) {
                int sel = dev->GetSelection();
                if (sel == TapeCable() && sel != lpt[port] && !MoveTapeTo(cassette_id(port))) {
                        dev->SetSelection(lpt[port]);
                        return;
                }
                lpt[port] = sel;
                Refresh(true);
        });
        row->Add(dev, 1);
        s->Add(row, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
        if (lpt[port] == TapeCable())
                AddText(s, "A cable that brings the earphone signal of a cassette recorder to one pin of the port, as "
                           "the home-made cables used to load ZX Spectrum tapes into Spectrum emulators for the PC. "
                           "The recorder is the Tape panel of the machine window: insert a tape image (TAP, TZX, PZX "
                           "or WAV) there and press play.");
        AddDeviceSettings(s, (device_t *)lpt_get_device(lpt[port]));
}

/* The cassette interface among the LPT devices. */
int ConfigDialog::TapeCable() const {
        for (int c = 0; lpt_device_get_name(c); c++) {
                const char *internal = lpt_device_get_internal_name(c);
                if (internal && !strcmp(internal, "tape"))
                        return c;
        }
        return -1;
}

/* Where the cassette recorder is plugged in, with what the dialog has now. */
wxString ConfigDialog::TapePlace() const {
        int port = lpt_cassette_port(tape_to.mb_str());
        if (port >= 0)
                return port < LptPorts() && lpt[port] == TapeCable()
                               ? wxString::Format("cassette interface on parallel port %d", port + 1)
                               : wxString("not connected");
        if (!tape_to.empty() && machine_has_audio_input(model, sound, gus, tape_to.mb_str()))
                return wxString("sound card, ") + audio_input_name(tape_to.mb_str());
        return "not connected";
}

/* Where the CD drive's audio goes, with what the dialog has now. */
wxString ConfigDialog::CdPlace() const {
        if (!cd_to.empty() && machine_has_audio_input(model, sound, gus, cd_to.mb_str()))
                return wxString("sound card, ") + audio_input_name(cd_to.mb_str());
        if (!cd_to.empty() && cd_direct)
                return "the machine's output";
        return "not connected";
}

/* Plugs the recorder into another input. There is one recorder: it leaves the
   place it was plugged into, and the cassette interface goes with it from the
   port it was on. A machine has one cassette interface. */
bool ConfigDialog::MoveTapeTo(const wxString &to) {
        int from_port = lpt_cassette_port(tape_to.mb_str());
        int to_port = lpt_cassette_port(to.mb_str());
        bool on_lpt = from_port >= 0 && from_port < LptPorts() && lpt[from_port] == TapeCable();
        bool on_card = !tape_to.empty() && from_port < 0 && machine_has_audio_input(model, sound, gus, tape_to.mb_str());
        if (to == tape_to && (on_lpt || on_card))
                return true;
        wxString msg;
        if (on_lpt)
                msg = wxString::Format("The cassette recorder is connected to the cassette interface on parallel port %d. ",
                                       from_port + 1) +
                      (to.empty() ? wxString("Disconnecting it takes the cassette interface off the port.")
                       : to_port >= 0
                               ? wxString::Format("Connecting it to parallel port %d moves the cassette interface there.",
                                                  to_port + 1)
                               : wxString::Format("Connecting it to the sound card's %s takes the cassette interface off "
                                                  "the port.",
                                                  audio_input_name(to.mb_str())));
        else if (on_card)
                msg = wxString::Format("The cassette recorder is connected to the sound card's %s. %s",
                                       audio_input_name(tape_to.mb_str()),
                                       to.empty() ? wxString("Disconnect it?")
                                       : to_port >= 0
                                               ? wxString::Format("Connecting it to parallel port %d takes it from there.",
                                                                  to_port + 1)
                                               : wxString::Format("Connecting it to the %s takes it from there.",
                                                                  audio_input_name(to.mb_str())));
        if (to_port >= 0 && lpt[to_port] > 0 && lpt[to_port] != TapeCable())
                msg += wxString(msg.empty() ? "" : " ") +
                       wxString::Format("Parallel port %d has %s now: the cassette interface replaces it.", to_port + 1,
                                        lpt_device_get_name(lpt[to_port]));
        if (!msg.empty() &&
            wx_messagebox(this, msg + "\n\nGo on?", "Machine settings", wxYES_NO | wxICON_QUESTION) != wxYES)
                return false;
        if (on_lpt)
                lpt[from_port] = 0;
        if (to_port >= 0) {
                /* One cassette interface: one left on another port, with nothing plugged into it, goes. */
                for (int n = 0; n < LPT_PORTS; n++)
                        if (lpt[n] == TapeCable())
                                lpt[n] = 0;
                lpt[to_port] = TapeCable();
        }
        tape_to = to;
        return true;
}

void ConfigDialog::ShowTape(wxSizer *s) {
        AddTitle(s, "Cassette recorder");
        AddText(s, "The recorder is the Tape panel of the machine window: insert a tape image (TAP, TZX, PZX or WAV) "
                   "there and press play. Its earphone output goes to one place: the cassette interface on a parallel "
                   "port (the home-made cables used to load ZX Spectrum tapes into Spectrum emulators for the PC), or the "
                   "line in or microphone of the sound card, for programs that load tapes through the card.");
        wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(new wxStaticText(detail, wxID_ANY, "Connected to:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
        wxChoice *choice = new wxChoice(detail, wxID_ANY);
        std::vector<wxString> places;
        choice->Append("Not connected");
        places.push_back("");
        if (TapeCable() >= 0)
                for (int n = 0; n < LptPorts(); n++) {
                        choice->Append("Cassette interface on " + PortName(n).Lower());
                        places.push_back(cassette_id(n));
                }
        const char *jacks[] = {"sound.line", "sound.mic"};
        for (const char *jack : jacks)
                if (machine_has_audio_input(model, sound, gus, jack)) {
                        choice->Append(wxString("Sound card: ") + audio_input_name(jack));
                        places.push_back(jack);
                }
        int sel = 0;
        wxString place = TapePlace();
        for (int i = 1; i < (int)places.size(); i++)
                if (places[i] == tape_to && place != "not connected")
                        sel = i;
        choice->SetSelection(sel);
        choice->Bind(wxEVT_CHOICE, [this, choice, places, sel](wxCommandEvent &) {
                if (!MoveTapeTo(places[choice->GetSelection()])) {
                        choice->SetSelection(sel);
                        return;
                }
                Refresh(true);
        });
        row->Add(choice, 1);
        s->Add(row, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
        if (places.size() <= 1 + (size_t)(TapeCable() >= 0 ? LptPorts() : 0))
                AddText(s, "The sound card has no input the recorder can be plugged into (Sound Blaster cards and their "
                           "clones have a microphone, the Pro and later a line in too).",
                        true);
        if (lpt_cassette_port(tape_to.mb_str()) >= 0)
                AddText(s, "The cassette interface's settings (the pin the signal goes to) are under its parallel port, "
                           "on the motherboard.",
                        true);
}

void ConfigDialog::ShowCdAudio(wxSizer *s) {
        AddTitle(s, "CD drive's audio");
        AddText(s, "The CD drive plays audio CDs through its analog output, which a cable takes to the sound card's CD "
                   "audio connector: the card mixes it at its CD volume and can record it.");
        bool has = machine_has_audio_input(model, sound, gus, "sound.cd");
        wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(new wxStaticText(detail, wxID_ANY, "Connected to:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
        wxChoice *choice = new wxChoice(detail, wxID_ANY);
        choice->Append("Not connected");
        /* Kept as the place to go to even on a card without the connector: the default, "sound.cd". */
        choice->Append(has ? wxString("Sound card: ") + audio_input_name("sound.cd") : wxString("The sound card's CD audio connector"));
        choice->SetSelection(cd_to.empty() ? 0 : 1);
        choice->Bind(wxEVT_CHOICE, [this, choice](wxCommandEvent &) {
                cd_to = choice->GetSelection() ? "sound.cd" : "";
                Refresh(true);
        });
        row->Add(choice, 1);
        s->Add(row, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
        if (!has)
                AddText(s, "The sound card has no CD audio connector (the Sound Blaster Pro and later, their clones and "
                           "the Ensoniq AudioPCI have one).",
                        true);
        wxCheckBox *direct = new wxCheckBox(detail, wxID_ANY, "With no sound card to take it, the machine plays the CD itself");
        direct->SetValue(cd_direct);
        direct->Bind(wxEVT_CHECKBOX, [this, direct](wxCommandEvent &) {
                cd_direct = direct->GetValue();
                Refresh(true);
        });
        s->Add(direct, 0, wxBOTTOM, FromDIP(4));
        AddText(s, "As MetaPC always did. Off, a machine without a sound card with a CD connector is silent when it plays "
                   "a CD, as the real one was (but for the drive's headphone socket).",
                true);
}

/* The serial ports the board has (machine_serial_ports). */
int ConfigDialog::BoardSerialPorts(uint16_t *addr) const {
        uint16_t a[SERIAL_PORTS];
        if (model < 0)
                return 0;
        int n = machine_serial_ports(model, &io, addr ? addr : a, SERIAL_PORTS);
        return n < SERIAL_PORTS ? n : SERIAL_PORTS;
}

/* The machine's serial ports: the board's, then the multi-I/O card's that are on, while there is room. */
int ConfigDialog::SerialPorts(uint16_t *addr) const {
        uint16_t a[SERIAL_PORTS];
        if (!addr)
                addr = a;
        int n = BoardSerialPorts(addr);
        if (multiio)
                for (const char *key : {"serial1", "serial2"})
                        if (CardSetting(key) && board_io_card_port(n, 0, SERIAL_PORTS) >= 0)
                                addr[n++] = (uint16_t)CardSetting(key);
        return n;
}

/* A serial port by its connector, not by the COM number the BIOS gives it: "Serial port 1 (3F8h)". */
wxString ConfigDialog::SerialName(int port) const {
        uint16_t addr[SERIAL_PORTS] = {0};
        SerialPorts(addr);
        if (!addr[port])
                return wxString::Format("Serial port %d", port + 1);
        return wxString::Format("Serial port %d (%03Xh)", port + 1, addr[port]);
}

bool ConfigDialog::MouseIsSerial() const { return (mouse_get_type(mouse) & MOUSE_TYPE_IF_MASK) == MOUSE_TYPE_SERIAL; }

/* The board's keyboard connector, BOARD_KEYBOARD_*: the real board's when The Retro Web says, else the emulated
   board's. */
int ConfigDialog::KeyboardPort() const {
        if (model < 0)
                return BOARD_KEYBOARD_NONE;
        return board_io_keyboard_port(&io, model_keyboard_port(model));
}

/* The board has a PS/2 mouse port, on its keyboard controller. */
/* "Keyboard port (AT)" */
wxString ConfigDialog::KeyboardPortName() const {
        switch (KeyboardPort()) {
        case BOARD_KEYBOARD_PS2:
                return "Keyboard port (PS/2)";
        case BOARD_KEYBOARD_AT:
                return "Keyboard port (AT)";
        case BOARD_KEYBOARD_XT:
                return "Keyboard port (XT)";
        default:
                return "Keyboard port";
        }
}

bool ConfigDialog::BoardHasPs2MousePort() const {
        return model >= 0 && board_io_ps2_mouse_port(&io, (models[model]->flags & MODEL_PS2) != 0);
}

bool ConfigDialog::MouseIsPs2() const { return (mouse_get_type(mouse) & MOUSE_TYPE_IF_MASK) == MOUSE_TYPE_PS2; }

/* Where the mouse is connected, after its name: ", on serial port 1". */
wxString ConfigDialog::MousePlace() const {
        if (MouseIsSerial())
                return wxString::Format(", on serial port %d", mouse_port + 1);
        if (MouseIsPs2())
                return ", on the PS/2 mouse port";
        return wxString();
}

/* The board's keyboard controller's connectors: 0 the keyboard's, 1 the PS/2 mouse's. */
void ConfigDialog::ShowKeyboardPort(wxSizer *s, int port) {
        if (port == 0) {
                int kind = KeyboardPort();
                AddTitle(s, KeyboardPortName());
                if (kind == BOARD_KEYBOARD_OWN)
                        AddText(s, "The machine's own keyboard connector: its keyboard speaks a protocol of its own, "
                                   "neither the XT's nor the AT's. The keyboard is always connected: it is the host's.");
                else
                        AddText(s, wxString("The keyboard connector of the motherboard: ") +
                                           (kind == BOARD_KEYBOARD_PS2  ? "a 6-pin mini-DIN (PS/2), on the keyboard controller."
                                            : kind == BOARD_KEYBOARD_AT ? "a 5-pin DIN (AT), on the keyboard controller."
                                                                        : "a 5-pin DIN (XT): the board reads the keyboard "
                                                                          "through its 8255 PPI, with no keyboard "
                                                                          "controller. An AT keyboard does not work on it.") +
                                           " The keyboard is always connected: it is the host's.");
                if (from_trw && io.keyboard != BOARD_IO_UNKNOWN)
                        AddText(s, "As The Retro Web lists it for this board.", true);
                return;
        }
        AddTitle(s, "Mouse port (PS/2)");
        AddText(s, "The mouse connector of the motherboard, on the keyboard controller next to the keyboard's. The BIOS "
                   "of a machine made with a PS/2 mouse (the IBM PS/1 and PS/2) reports error 8602 when it finds none.");
        bool here = MouseIsPs2();
        wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(new wxStaticText(detail, wxID_ANY, "Device:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
        wxChoice *dev = new wxChoice(detail, wxID_ANY);
        std::vector<int> list;
        if (!here) {
                dev->Append("None");
                list.push_back(-1);
                dev->SetSelection(0);
        }
        for (int c = 0; mouse_get_name(c); c++)
                if ((mouse_get_type(c) & MOUSE_TYPE_IF_MASK) == MOUSE_TYPE_PS2 && MouseValid(mouse_get_type(c), model)) {
                        dev->Append(mouse_get_name(c));
                        if (here && c == mouse)
                                dev->SetSelection(list.size());
                        list.push_back(c);
                }
        dev->Bind(wxEVT_CHOICE, [this, dev, list, here](wxCommandEvent &) {
                int sel = list[dev->GetSelection()];
                if (sel < 0)
                        return;
                if (!here) {
                        wxString msg = wxString::Format("The machine has one mouse: %s%s. Put a %s on the PS/2 mouse port "
                                                        "in its place?",
                                                        mouse_get_name(mouse), MousePlace(), mouse_get_name(sel));
                        if (wx_messagebox(this, msg, "Machine settings", wxYES_NO | wxICON_QUESTION) != wxYES) {
                                dev->SetSelection(0);
                                return;
                        }
                }
                mouse = sel;
                Refresh(true);
        });
        row->Add(dev, 1);
        s->Add(row, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
        if (here)
                AddText(s, "The machine has one mouse: to take it off this port, connect it to a serial port, or choose "
                           "another kind of mouse under Mouse.",
                        true);
}

void ConfigDialog::ShowSerial(wxSizer *s, int port) {
        uint16_t addr[SERIAL_PORTS] = {0};
        SerialPorts(addr);
        AddTitle(s, SerialName(port));
        if (port >= BoardSerialPorts())
                AddText(s, wxString::Format("A serial port of the multi-I/O card, at %03Xh: its \"Serial port A\" and "
                                            "\"Serial port B\" settings, jumpers on the card, set the addresses or "
                                            "turn them off. When it starts, the BIOS gives the ports it finds their "
                                            "COM numbers.",
                                            addr[port]));
        else if (addr[port])
                AddText(s, wxString::Format("A serial port on the motherboard, at %03Xh. When it starts, the BIOS gives "
                                            "the ports it finds their COM numbers, in the order it looks for them: the "
                                            "number is the BIOS's, not the connector's.",
                                            addr[port]));
        else
                AddText(s, "A serial port of the motherboard's I/O chip: its address and interrupt are set by the BIOS, "
                           "in its setup on most boards. When it starts, the BIOS gives the ports it finds their COM "
                           "numbers, in the order it looks for them.");
        bool here = MouseIsSerial() && mouse_port == port;
        wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(new wxStaticText(detail, wxID_ANY, "Device:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
        wxChoice *dev = new wxChoice(detail, wxID_ANY);
        std::vector<int> list;
        if (!here) {
                dev->Append("None");
                list.push_back(-1);
                dev->SetSelection(0);
        }
        for (int c = 0; mouse_get_name(c); c++)
                if ((mouse_get_type(c) & MOUSE_TYPE_IF_MASK) == MOUSE_TYPE_SERIAL && MouseValid(mouse_get_type(c), model)) {
                        dev->Append(mouse_get_name(c));
                        if (here && c == mouse)
                                dev->SetSelection(list.size());
                        list.push_back(c);
                }
        dev->Bind(wxEVT_CHOICE, [this, dev, list, port, here](wxCommandEvent &) {
                int sel = list[dev->GetSelection()];
                if (sel < 0)
                        return;
                if (!here) {
                        wxString msg = MouseIsSerial()
                                               ? wxString::Format("The mouse is connected to serial port %d. Move it to "
                                                                  "serial port %d?",
                                                                  mouse_port + 1, port + 1)
                                               : wxString::Format("The machine has one mouse: %s. Put a %s on serial port "
                                                                  "%d in its place?",
                                                                  mouse_get_name(mouse), mouse_get_name(sel), port + 1);
                        if (wx_messagebox(this, msg, "Machine settings", wxYES_NO | wxICON_QUESTION) != wxYES) {
                                dev->SetSelection(0);
                                return;
                        }
                }
                mouse = sel;
                mouse_port = port;
                Refresh(true);
        });
        row->Add(dev, 1);
        s->Add(row, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
        if (here)
                AddText(s, "The machine has one mouse: to take it off this port, connect it to another one, or choose "
                           "another kind of mouse under Mouse.",
                        true);
}

void ConfigDialog::ShowMouse(wxSizer *s) {
        AddTitle(s, "Mouse device");
        wxChoice *choice = new wxChoice(detail, wxID_ANY);
        std::vector<int> list;
        for (int c = 0; mouse_get_name(c); c++)
                if (MouseValid(mouse_get_type(c), model)) {
                        choice->Append(mouse_get_name(c));
                        if (c == mouse)
                                choice->SetSelection(list.size());
                        list.push_back(c);
                }
        if (choice->GetSelection() == wxNOT_FOUND)
                choice->SetSelection(0);
        choice->Bind(wxEVT_CHOICE, [this, choice, list](wxCommandEvent &) {
                mouse = list[choice->GetSelection()];
                Refresh(true);
        });
        s->Add(choice, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
        if (MouseIsSerial() && SerialPorts() > 0) {
                wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
                row->Add(new wxStaticText(detail, wxID_ANY, "Connected to:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
                wxChoice *port = new wxChoice(detail, wxID_ANY);
                for (int n = 0; n < SerialPorts(); n++)
                        port->Append(SerialName(n));
                port->SetSelection(mouse_port < SerialPorts() ? mouse_port : 0);
                port->Bind(wxEVT_CHOICE, [this, port](wxCommandEvent &) {
                        mouse_port = port->GetSelection();
                        Refresh(true);
                });
                row->Add(port, 1);
                s->Add(row, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
        }
}

const char *const *ConfigDialog::GamePortPlaces() {
        static const char *const places[] = {GAMEPORT_BOARD, GAMEPORT_SOUND, GAMEPORT_GUS, GAMEPORT_IO};
        return places;
}

#define GAME_PORTS 4

/* A card's jumper for its game port: its "gameport" setting, on when the card has none. */
static bool gameport_jumper(const DeviceConfigChanges &changes, device_t *device) {
        if (!device || !device->config)
                return true;
        for (device_config_t *c = device->config; c->type != -1; c++)
                if (!strcmp(c->name, "gameport"))
                        return changes.Get(device, c) != 0;
        return true;
}

bool ConfigDialog::HasGamePort(int n) const {
        switch (n) {
        case 0:
                return model >= 0 && machine_gameport(model, &io) != 0;
        case 1:
                return sound_card_gameport(sound) == SOUND_GAMEPORT_BY_DRIVER ||
                       (sound_card_gameport(sound) && gameport_jumper(device_changes, sound_card_getdevice(sound)));
        case 2:
                return gus && gameport_jumper(device_changes, &gus_device);
        case 3:
                return multiio && CardSetting("gameport");
        }
        return false;
}

wxString ConfigDialog::GamePortName(int n) const {
        uint16_t addr = n == 0 ? machine_gameport(model, &io) : n == 1 ? sound_card_gameport(sound) : n == 2 ? 0x201 : 0x200;
        if (addr == SOUND_GAMEPORT_BY_DRIVER)
                return "Game port (200h-218h)";
        return wxString::Format("Game port (%03Xh)", addr);
}

int ConfigDialog::JoystickAt() const {
        for (int n = 0; n < GAME_PORTS; n++)
                if (joy_port == GamePortPlaces()[n] && HasGamePort(n))
                        return n;
        for (int n = 0; n < GAME_PORTS; n++)
                if (HasGamePort(n))
                        return n;
        return -1;
}

void ConfigDialog::AddGamePort(const wxTreeItemId &parent, int n) {
        if (n < 0 || !HasGamePort(n))
                return;
        AddNode(parent, GamePortName(n) + ": " + (JoystickAt() == n ? wxString(joystick_get_name(joystick)) : "None"),
                ICON_JOYSTICK, NODE_JOYSTICK, n);
}

void ConfigDialog::ShowJoystick(wxSizer *s, int n) {
        static const char *const where[] = {"on the motherboard", "on the sound card", "on the Gravis UltraSound",
                                            "on the multi-I/O card"};
        AddTitle(s, GamePortName(n));
        if (n == 0)
                AddText(s, "The game port on the motherboard.");
        else if (n == 1 && sound_card_gameport(sound) == SOUND_GAMEPORT_BY_DRIVER)
                AddText(s, "The sound card's game port. Its driver turns it on and puts it at 200h, 208h, 210h or 218h; "
                           "until then a joystick plugged in here works from the machine's first other game port, if "
                           "it has one.");
        else
                AddText(s, wxString::Format("The game port %s, at %s. A jumper on the card turns it off (its "
                                            "\"Game port\" setting).",
                                            where[n], n == 2 ? "201h" : "200h-207h"));

        int at = JoystickAt();
        if (at != n) {
                AddText(s, wxString::Format("Nothing is plugged in here: the %s is plugged into the game port %s.",
                                            joystick_get_name(joystick), where[at]));
                wxButton *move = new wxButton(detail, wxID_ANY, "Plug the joystick in here");
                move->Bind(wxEVT_BUTTON, [this, n](wxCommandEvent &) {
                        joy_port = GamePortPlaces()[n];
                        Refresh(true);
                });
                s->Add(move, 0, wxBOTTOM, FromDIP(8));
                return;
        }

        int others = 0;
        for (int k = 0; k < GAME_PORTS; k++)
                others += k != n && HasGamePort(k);
        if (others)
                AddText(s, "The machine has other game ports: to move the joystick, open the one it should go into.");
        s->Add(new wxStaticText(detail, wxID_ANY, "Plugged in here:"), 0, wxBOTTOM, FromDIP(4));
        wxChoice *choice = new wxChoice(detail, wxID_ANY);
        for (int c = 0; joystick_get_name(c); c++)
                choice->Append(joystick_get_name(c));
        choice->SetSelection(joystick);
        s->Add(choice, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
        wxBoxSizer *buttons = new wxBoxSizer(wxHORIZONTAL);
        for (int c = 0; c < 4; c++) {
                wxButton *b = new wxButton(detail, wxID_ANY, wxString::Format("Joystick %d...", c + 1));
                b->Enable(joystick_get_max_joysticks(joystick) >= c + 1);
                b->Bind(wxEVT_BUTTON, [this, c](wxCommandEvent &) { JoystickConfigDialog::Open(this, c, joystick); });
                buttons->Add(b, 0, wxRIGHT, FromDIP(4));
        }
        s->Add(buttons, 0);
        choice->Bind(wxEVT_CHOICE, [this, choice](wxCommandEvent &) {
                joystick = choice->GetSelection();
                Refresh(true);
        });
}

/* ---------------------------------------------------------------- drives */

void ConfigDialog::DriveNew(int drive) {
        HdNewDialog dlg(this);
        if (dlg.ShowModal() == wxID_OK) {
                drives[drive] = {dlg.geometry.spt, dlg.geometry.hpc, dlg.geometry.cyl, dlg.name};
                hd_changed = true;
                Refresh(true);
        }
}

void ConfigDialog::CheckHdType(off_t sz, HdGeometryDialog::HdGeometry &g) {
        g.type = 0;

        if (StorageIsMfm()) {
                for (int c = 0; c < NUM_HD_TYPES; c++) {
                        const HdGeometryDialog::HdType &t = HdGeometryDialog::hd_types[c];
                        if ((off_t)t.cylinders * t.heads * 17 * 512 == sz) {
                                g.spt = 17;
                                g.hpc = HdGeometryDialog::hd_types[c].heads;
                                g.cyl = HdGeometryDialog::hd_types[c].cylinders;
                                g.type = c + 1;
                                return;
                        }
                }
                g.spt = 63;
                g.hpc = 16;
                g.cyl = ((sz / 512) / 16) / 63;
        } else if ((sz % 17) == 0 && sz <= 142606336) {
                g.spt = 17;

                if (sz <= 26738688)
                        g.hpc = 4;
                else if ((sz % 3072) == 0 && sz <= 53477376)
                        g.hpc = 6;
                else {
                        int c;
                        for (c = 5; c < 16; c++) {
                                if ((sz % (c * 512)) == 0 && sz <= 1024 * c * 17 * 512)
                                        break;
                                if (c == 5)
                                        c++;
                        }
                        g.hpc = c;
                }
                g.cyl = (int)((sz / 512) / g.hpc) / 17;
        } else {
                g.spt = 63;
                g.hpc = 16;
                g.cyl = ((sz / 512) / 16) / 63;
        }
}

void ConfigDialog::DriveFile(int drive) {
        wxString file;
        if (!wx_getfile(this,
                        "Hard disk image (*.img;*.vhd)|*.img;*.vhd|RAM disk image (*.rdimg;*.rdvhd)|*.rdimg;*.rdvhd|All files "
                        "(*.*)|*.*",
                        "", file))
                return;

        wxCharBuffer path = file.mb_str();
        FILE *f = fopen(path, "rb");
        if (!f) {
                wx_messagebox(this, "Can't open file for read", "MetaPC error", wxOK);
                return;
        }

        HdGeometryDialog::HdGeometry g = {0, 0, 0, 0};
        if (mvhd_file_is_vhd(f)) {
                fclose(f);
                int vhd_error = 0;
                MVHDMeta *vhd = mvhd_open(path, false, &vhd_error);
                if (!vhd) {
                        wx_messagebox(this, mvhd_strerr((MVHDError)vhd_error), "MetaPC error", wxOK);
                        return;
                }
                if (vhd_error == MVHD_ERR_TIMESTAMP) {
                        const char *ts_warning =
                                "WARNING: VHD PARENT/CHILD TIMESTAMPS DO NOT MATCH!\n\n"
                                "This could indicate that the parent image was modified after this VHD was created.\n\n"
                                "This could also happen if the VHD files were moved/copied, or the differencing VHD was "
                                "created with DiskPart.\n\n"
                                "Do you wish to fix this error after a file copy or DiskPart creation?";
                        if (wx_messagebox(this, ts_warning, "MetaPC error", wxYES_NO | wxNO_DEFAULT) != wxYES) {
                                mvhd_close(vhd);
                                return;
                        }
                        if (mvhd_diff_update_par_timestamp(vhd, &vhd_error) != 0) {
                                wx_messagebox(this, "Can't fix VHD timestamps", "MetaPC error", wxOK);
                                mvhd_close(vhd);
                                return;
                        }
                }
                MVHDGeom geom = mvhd_get_geometry(vhd);
                g.cyl = geom.cyl;
                g.hpc = geom.heads;
                g.spt = geom.spt;
                HdGeometryDialog::AdjustVhdGeometryForPcem(g);
                mvhd_close(vhd);
        } else {
                fseeko64(f, -1, SEEK_END);
                off_t sz = ftello64(f) + 1;
                fclose(f);
                CheckHdType(sz, g);
        }

        HdSizeDialog dlg(this, g);
        if (dlg.ShowModal() == wxID_OK) {
                drives[drive] = {g.spt, g.hpc, g.cyl, file};
                hd_changed = true;
                Refresh(true);
        }
}

/* Uses a removable disk of this computer, such as a CompactFlash card in a USB reader, as the hard
   disk. The geometry is the one the card reports, so the same values work in the BIOS of a real
   machine. */
void ConfigDialog::DriveHostDisk(int drive) {
        if (StorageIsMfm()) {
                wx_messagebox(this, "A CompactFlash card needs an IDE or SCSI hard disk controller.", "MetaPC", wxOK);
                return;
        }

        std::vector<hostdisk_info_t> list(HOSTDISK_MAX);
        int n;
        {
                wxBusyCursor busy;
                n = hostdisk_enumerate(list.data(), HOSTDISK_MAX);
        }

        std::vector<int> usable;
        wxArrayString choices;
        for (int i = 0; i < n; i++) {
                const hostdisk_info_t &d = list[i];
                if (!d.usable)
                        continue;
                usable.push_back(i);
                choices.Add(wxString::Format("%s  -  %llu MB  -  C %d  H %d  S %d   (%s)", wxString::FromUTF8(d.model),
                                             (unsigned long long)(d.sectors / 2048), d.cyl, d.hpc, d.spt,
                                             wxString::FromUTF8(d.path)));
        }

        if (usable.empty()) {
                wx_messagebox(this, "No CompactFlash card or other removable disk was found.\n\nInsert the card in the reader and try again.",
                              "MetaPC", wxOK);
                return;
        }

        wxSingleChoiceDialog dlg(this,
                                 wxString::Format("Choose the card to use as hard disk %c:.\n\n"
                                                  "The emulated machine reads and writes the card directly: "
                                                  "whatever it holds may be overwritten."
#ifdef _WIN32
                                                  "\n\nWindows will ask for administrator permission when the machine starts."
#endif
                                                  ,
                                                  'C' + drive),
                                 "Use a CompactFlash card", choices);
        if (dlg.ShowModal() != wxID_OK)
                return;

        const hostdisk_info_t &d = list[usable[dlg.GetSelection()]];
        HdGeometryDialog::HdGeometry g = {d.spt, d.hpc, d.cyl, 0};
        if (!HdGeometryDialog::ValidateGeometry(this, g))
                return;
        drives[drive] = {d.spt, d.hpc, d.cyl, wxString::FromUTF8(d.path)};
        hd_changed = true;
        Refresh(true);
}

/* ---------------------------------------------------------------- the machine's files */

static const char *HD_WILDCARD = "Hard disk image (*.img;*.vhd)|*.img;*.vhd|RAM disk image (*.rdimg;*.rdvhd)|*.rdimg;*.rdvhd|"
                                 "All files (*.*)|*.*";
static const char *DISC_WILDCARD = "Disc image (*.img;*.ima;*.fdi)|*.img;*.ima;*.fdi|All files (*.*)|*.*";
static const char *CD_WILDCARD = "CD-ROM image (*.iso;*.cue)|*.iso;*.cue|All files (*.*)|*.*";
static const char *BIOS_WILDCARD = "BIOS image (*.bin;*.rom)|*.bin;*.rom|All files (*.*)|*.*";
static const char *TAPE_WILDCARD = "Tape images (*.tap;*.tzx;*.pzx;*.wav)|*.tap;*.tzx;*.pzx;*.wav;*.TAP;*.TZX;*.PZX;*.WAV|"
                                   "All files (*.*)|*.*";

std::vector<ConfigDialog::MachineFile> ConfigDialog::Files() {
        std::vector<MachineFile> files;
        for (int c = 0; c < NUM_DRIVES; c++)
                if (c != cdrom_channel && c != zip_channel && !drives[c].fn.empty())
                        files.push_back({"Hard disk: " + DriveName(c), &drives[c].fn, false, HD_WILDCARD, true});
        for (int c = 0; c < 2; c++)
                if (fdd_type[c] || !disc_fn[c].empty())
                        files.push_back({wxString::Format("Floppy disk in drive %c:", 'A' + c), &disc_fn[c], false,
                                         DISC_WILDCARD, true});
        /* An image the CD drive does not use (it uses a drive of this computer) is never missing. */
        if (cdrom_channel >= 0 || !cd_image.empty())
                files.push_back({"CD image", &cd_image, false, CD_WILDCARD, ::cdrom_drive == CDROM_IMAGE});
        if (!bios_path.empty())
                files.push_back({"BIOS image", &bios_path, false, BIOS_WILDCARD, true});
        if (!roms_folder.empty())
                files.push_back({"The machine's own ROM folder", &roms_folder, true, wxString(), true});
        if (!tape_file.empty())
                files.push_back({"Tape in the cassette recorder", &tape_file, false, TAPE_WILDCARD, true});
        return files;
}

bool ConfigDialog::FileMissing(const wxString &path, bool checked) {
        if (!checked || path.empty())
                return false;
        wxScopedCharBuffer local = path.mb_str();
        return !local.data() || (!hostdisk_is_device_path(local.data()) && !machine_path_exists(local.data()));
}

int ConfigDialog::MissingCount() {
        int n = 0;
        for (const MachineFile &f : Files())
                n += FileMissing(*f.path, f.checked);
        for (const std::vector<wxString> &list : media)
                for (const wxString &file : list)
                        n += FileMissing(file, true);
        return n;
}

wxString ConfigDialog::FilesLabel() {
        int n = MissingCount();
        return n ? wxString::Format("Files: %d missing", n) : wxString("Files");
}

wxArrayString ConfigDialog::MissingFiles() {
        wxArrayString missing;
        auto check = [&missing](const wxString &what, const char *path, bool checked) {
                if (FileMissing(wxString(path), checked))
                        missing.Add(what + ": " + wxString(path));
        };
        for (int c = 0; c < NUM_DRIVES; c++)
                if (c != ::cdrom_channel && c != ::zip_channel)
                        check(wxString::Format("Hard disk %c:", 'C' + c), ide_fn[c], true);
        for (int c = 0; c < 2; c++)
                check(wxString::Format("Floppy disk in drive %c:", 'A' + c), discfns[c], true);
        if (::cdrom_channel >= 0)
                check("CD image", image_path, ::cdrom_drive == CDROM_IMAGE);
        if (custom_bios_applies(models[::model]->id))
                check("BIOS image", custom_bios_path, true);
        check("The machine's own ROM folder", machine_roms_path, true);
        check("Tape in the cassette recorder", tape_deck_configured_path(), true);
        return missing;
}

void ConfigDialog::ShowFiles(wxSizer *s) {
        AddTitle(s, "Files");
        AddText(s, "Where the files of this machine are. One that is not there is marked: type where it is now, or "
                   "browse for it.");

        wxStaticText *h = new wxStaticText(detail, wxID_ANY, "Configuration file");
        h->SetFont(h->GetFont().Bold());
        s->Add(h, 0, wxBOTTOM, FromDIP(4));
        wxBoxSizer *cfg_row = new wxBoxSizer(wxHORIZONTAL);
        bool cfg_saved = !cfg_path.empty() && wxFileExists(cfg_path);
        wxTextCtrl *cfg = new wxTextCtrl(detail, wxID_ANY, cfg_saved ? cfg_path : wxString("Not saved yet"),
                                         wxDefaultPosition, wxDefaultSize, wxTE_READONLY);
        cfg_row->Add(cfg, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
        wxButton *open = new wxButton(detail, wxID_ANY, "Open folder");
        open->Enable(cfg_saved);
        open->SetToolTip("Opens the folder that holds the configuration file");
        open->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { wxLaunchDefaultApplication(wxFileName(cfg_path).GetPath()); });
        cfg_row->Add(open, 0, wxALIGN_CENTER_VERTICAL);
        s->Add(cfg_row, 0, wxEXPAND | wxBOTTOM, FromDIP(8));

        std::vector<MachineFile> files = Files();
        s->Add(new wxStaticLine(detail), 0, wxEXPAND | wxTOP | wxBOTTOM, FromDIP(6));
        if (files.empty())
                AddText(s, "The machine uses no other files.", true);
        for (const MachineFile &f : files) {
                wxStaticText *label = new wxStaticText(detail, wxID_ANY, f.label);
                label->SetFont(label->GetFont().Bold());
                s->Add(label, 0, wxBOTTOM, FromDIP(4));
                wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
                wxTextCtrl *text = new wxTextCtrl(detail, wxID_ANY, *f.path);
                text->SetHint("None");
                row->Add(text, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
                wxButton *browse = new wxButton(detail, wxID_ANY, "Browse...");
                row->Add(browse, 0, wxALIGN_CENTER_VERTICAL);
                s->Add(row, 0, wxEXPAND | wxBOTTOM, FromDIP(2));
                wxStaticText *status = new wxStaticText(detail, wxID_ANY, wxEmptyString);
                s->Add(status, 0, wxBOTTOM, FromDIP(10));

                wxString *target = f.path;
                bool checked = f.checked;
                auto show_status = [status, target, checked]() {
                        wxString what;
                        wxScopedCharBuffer local = target->mb_str();
                        if (FileMissing(*target, checked)) {
                                what = "Missing: there is nothing there.";
                                status->SetForegroundColour(wxColour(200, 0, 0));
                        } else {
                                if (!target->empty() && local.data() && hostdisk_is_device_path(local.data()))
                                        what = "A disk of this computer.";
                                else if (!target->empty() && !checked)
                                        what = "Not in use: the CD drive uses a drive of this computer.";
                                status->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
                        }
                        status->SetLabel(what);
                };
                show_status();
                text->Bind(wxEVT_TEXT, [this, text, target, show_status](wxCommandEvent &) {
                        *target = text->GetValue().Strip(wxString::both);
                        show_status();
                        if (files_item.IsOk())
                                tree->SetItemText(files_item, FilesLabel());
                        detail->Layout();
                });
                wxString title = "Choose: " + f.label;
                bool folder = f.folder;
                wxString wildcard = f.wildcard;
                browse->Bind(wxEVT_BUTTON, [this, text, target, folder, wildcard, title](wxCommandEvent &) {
                        wxString result;
                        if (folder) {
                                wxDirDialog dlg(this, title, wxDirExists(*target) ? *target : wxString(pcem_path));
                                if (dlg.ShowModal() != wxID_OK)
                                        return;
                                result = dlg.GetPath();
                        } else if (!wx_getfile(this, wildcard, *target, result, title))
                                return;
                        text->SetValue(result);
                });
        }

        s->Add(new wxStaticLine(detail), 0, wxEXPAND | wxTOP | wxBOTTOM, FromDIP(6));
        AddText(s, "The discs and tapes that belong to this machine, such as the ones its software comes on. They go into "
                   "its .metapc file when it is exported, and the panels of the drives and the cassette recorder offer "
                   "them first while it runs.");
        for (int kind = 0; kind < MACHINE_MEDIA_KINDS; kind++)
                ShowMedia(s, kind);
}

/* The list of the machine's own floppies, CDs or tapes, to add images to and take them out of. */
void ConfigDialog::ShowMedia(wxSizer *s, int kind) {
        static const struct {
                const char *heading, *add, *title, *wildcard;
        } texts[MACHINE_MEDIA_KINDS] = {
                {"The machine's floppy discs", "Add floppy images...", "Add floppy images", DISC_WILDCARD},
                {"The machine's CDs", "Add CD images...", "Add CD images", CD_WILDCARD},
                {"The machine's tapes", "Add tape images...", "Add tape images", TAPE_WILDCARD},
        };
        wxStaticText *h = new wxStaticText(detail, wxID_ANY, texts[kind].heading);
        h->SetFont(h->GetFont().Bold());
        s->Add(h, 0, wxBOTTOM, FromDIP(4));

        wxListBox *list = new wxListBox(detail, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(-1, 90)), 0, NULL,
                                        wxLB_EXTENDED | wxLB_HSCROLL);
        s->Add(list, 0, wxEXPAND | wxBOTTOM, FromDIP(4));
        wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
        wxButton *add = new wxButton(detail, wxID_ANY, texts[kind].add);
        wxButton *remove = new wxButton(detail, wxID_ANY, "Remove");
        remove->SetToolTip("Takes the chosen images out of the list. Their files are not deleted.");
        row->Add(add, 0, wxRIGHT, FromDIP(6));
        row->Add(remove, 0);
        s->Add(row, 0, wxBOTTOM, FromDIP(10));

        auto fill = [this, list, remove, kind]() {
                list->Clear();
                for (const wxString &file : media[kind])
                        list->Append(wxFileName(file).GetFullName() + (FileMissing(file, true) ? "  (missing)  " : "  ") + "-  " +
                                     file);
                remove->Enable(false);
                if (files_item.IsOk())
                        tree->SetItemText(files_item, FilesLabel());
        };
        fill();
        list->Bind(wxEVT_LISTBOX, [list, remove](wxCommandEvent &) {
                wxArrayInt chosen;
                remove->Enable(list->GetSelections(chosen) > 0);
        });
        add->Bind(wxEVT_BUTTON, [this, fill, kind](wxCommandEvent &) {
                wxArrayString chosen;
                if (!wx_getfiles(this, texts[kind].wildcard, chosen, texts[kind].title))
                        return;
                /* Disk 2 before disk 10, whatever order the file dialog gives them in. */
                chosen.Sort(wxCmpNaturalGeneric);
                wxString refused;
                for (const wxString &file : chosen) {
                        bool listed = false;
                        for (const wxString &old : media[kind])
                                listed |= wxFileName(old).SameAs(wxFileName(file));
                        if (listed)
                                continue;
                        if (machine_media_path_fits(file))
                                media[kind].push_back(file);
                        else
                                refused += "\n" + file;
                }
                fill();
                if (!refused.empty())
                        wx_messagebox(this, "The path of these images is too long, or has characters that cannot be used in a "
                                            "machine configuration:" + refused,
                                      "MetaPC", wxOK | wxICON_WARNING);
        });
        remove->Bind(wxEVT_BUTTON, [this, list, fill, kind](wxCommandEvent &) {
                wxArrayInt chosen;
                list->GetSelections(chosen);
                std::vector<wxString> kept;
                for (int i = 0; i < (int)media[kind].size(); i++)
                        if (chosen.Index(i) == wxNOT_FOUND)
                                kept.push_back(media[kind][i]);
                media[kind] = kept;
                fill();
        });
}

/* ---------------------------------------------------------------- saving */

/* Copies the ROM files the user chose into the machine's own ROM folder, which the machine looks in
   before the shared ones. */
bool ConfigDialog::InstallOwnRoms(const wxString &machine_name) {
        wxString error;
        if (machine_roms_path[0] && wxDirExists(wxString(machine_roms_path))) {
                if (machine_file_copy_roms(wxString(machine_roms_path), own_rom_files, error))
                        return true;
        } else {
                wxString name = !machine_name.empty() ? machine_name : wxString(config_name);
                if (name.empty())
                        name = "machine";
                wxString folder = machine_file_install_roms(name, own_rom_files, error);
                if (!folder.empty()) {
                        wx_strlcpy(machine_roms_path, folder, sizeof(machine_roms_path));
                        return true;
                }
        }
        wx_messagebox(this, error, "MetaPC", wxOK | wxICON_WARNING);
        return false;
}

/* What must be right before the machine can be saved. */
bool ConfigDialog::Validate() {
        if (check_name) {
                wxString error = check_name(name_ctrl->GetValue().Strip(wxString::both));
                if (!error.empty()) {
                        wx_messagebox(this, error, "Machine settings", wxOK | wxICON_INFORMATION);
                        name_ctrl->SetFocus();
                        return false;
                }
        }
        if (model < 0) {
                wx_messagebox(this, "Choose the machine's motherboard first.", "Machine settings", wxOK | wxICON_INFORMATION);
                Select(Key(NODE_BOARD, 0));
                return false;
        }
#ifdef USE_NETWORKING
        if (CardPresent(CAT_NETWORK)) {
                bool valid;
                NormalizeMacaddr(macaddr, &valid);
                if (!valid) {
                        wx_messagebox(this, "Invalid MAC address. Use the form XX:XX:XX:XX:XX:XX, or leave it blank for the default.",
                                      "MetaPC error", wxOK);
                        Select(Key(NODE_CARD, CAT_NETWORK));
                        return false;
                }
        }
#endif
        if (gfx == NO_VIDEO) {
                wx_messagebox(this, "The machine has no video: put a video card in a slot.", "Machine settings",
                              wxOK | wxICON_INFORMATION);
                return false;
        }
        /* Hard disks without a controller are invisible to the BIOS, which may then hang waiting for
           them: offer a controller card in a free slot. */
        if (!HasDriveController()) {
                bool has_disk = false;
                for (int c = 0; c < NUM_DRIVES; c++)
                        if (c != cdrom_channel && c != zip_channel && !drives[c].fn.empty())
                                has_disk = true;
                if (has_disk) {
                        const char *suggested = BoardIsAt() ? "ide" : "xtide";
                        int slot = -1;
                        Card card;
                        bool found = false;
                        for (const Card &c : AllCards())
                                if (c.cat == CAT_STORAGE && !strcmp(hdd_controller_get_internal_name(c.id), suggested)) {
                                        card = c;
                                        found = true;
                                }
                        for (int i = 0; found && i < (int)layout.slots.size() && slot < 0; i++)
                                if (CardInSlot(i) < 0 && Fits(card, i))
                                        slot = i;
                        if (found && slot >= 0) {
                                int answer = wx_messagebox(this,
                                                           wxString::Format("This machine has a hard disk but no hard disk "
                                                                            "controller, so its BIOS cannot see the disk and may "
                                                                            "hang looking for it.\n\nPut a %s card in %s?",
                                                                            card.name, SlotName(slot)),
                                                           "MetaPC", wxYES_NO | wxCANCEL | wxICON_QUESTION);
                                if (answer == wxCANCEL)
                                        return false;
                                if (answer == wxYES) {
                                        SetCard(card);
                                        slot_of[CAT_STORAGE] = slot;
                                }
                        }
                }
        }
        /* A machine starts only with its BIOS: its ROM set, a BIOS image or ROM files of the user's own. */
        if (!romspresent[models[model]->id] && bios_path.empty() && !(use_own_roms && own_rom_model == model)) {
                wx_messagebox(this,
                              wxString("The ROM files of ") + models[model]->name +
                                      " are not installed. Choose its ROM files, or a BIOS image, under Motherboard.",
                              "MetaPC", wxOK | wxICON_INFORMATION);
                Select(Key(NODE_BOARD, 0));
                return false;
        }
        return true;
}

void ConfigDialog::Save() {
        bool own_roms = use_own_roms && own_rom_model == model;
        wxString configured_bios = custom_bios_applies(models[model]->id) ? wxString(custom_bios_path) : wxString();
        /* The machine's own ROM folder, moved on the Files page: the BIOS comes from it. */
        bool bios_changed = model != ::model || bios_path != configured_bios || own_roms ||
                            roms_folder != wxString(machine_roms_path);
        int new_gfx = gfx == NO_VIDEO ? 0 : gfx;
        wxString new_hdd = hdd.empty() ? wxString("none") : hdd;
        /* The emulator runs a board's built-in IDE only as the "ide" controller: without a storage card,
           that is what the board has. */
        if (new_hdd == "none" && (models[model]->flags & MODEL_HAS_IDE))
                new_hdd = "ide";
        bool hdd_changed = new_hdd != wxString(hdd_controller_name);
        TrwLimits saved = trw_load_limits();
        /* the same board on other hardware (tried on another chipset) is a change too */
        bool trw_changed = from_trw != saved.active || (from_trw && (limits.url != saved.url || model != saved.model));
#ifdef USE_NETWORKING
        bool mac_valid;
        wxString new_macaddr = NormalizeMacaddr(macaddr, &mac_valid);
        bool macaddr_changed = new_macaddr != wxString(wx_config_get_string(CFG_MACHINE, NULL, "macaddr", ""));
#endif
        /* The bus of each card's slot, which picks the version emulated of cards sold for several. */
        std::map<wxString, wxString> buses;
        for (int c = 0; c < CAT_COUNT; c++)
                if (CardPresent((Category)c) && slot_of[c] >= 0)
                        buses[wxString(CategoryKey((Category)c)) + "_bus"] =
                                wxString(board_bus_name(board_card_bus_in_slot(CurrentCard((Category)c).buses,
                                                                               layout.slots[slot_of[c]])))
                                        .Lower();
        bool buses_changed = false;
        for (int c = 0; c < CAT_COUNT; c++) {
                wxString key = wxString(CategoryKey((Category)c)) + "_bus";
                wxString saved = wx_config_get_string(CFG_MACHINE, SLOTS_SECTION, key.mb_str(), "");
                buses_changed |= saved != (buses.count(key) ? buses[key] : wxString());
        }
        bool parts_changed = false;
        for (int k = 0; k < BOARD_PART_KINDS; k++)
                parts_changed |= board_parts[k] != wxString(board_part_chosen[k]);
        bool drives_changed = hd_changed;
        bool lpt_changed = false;
        for (int n = 0; n < LPT_PORTS; n++)
                lpt_changed |= lpt[n] != lpt_device_get_from_internal_name(lpt_port_device[n]);
        for (int c = 0; c < NUM_DRIVES; c++)
                drives_changed |= drives[c].fn != wxString(ide_fn[c]) || drives[c].spt != hdc[c].spt ||
                                  drives[c].hpc != hdc[c].hpc || drives[c].cyl != hdc[c].tracks;

        if (model != ::model || new_gfx != gfxcard || mem != mem_size || fpu != fpu_type || cms != (bool)GAMEBLASTER ||
            gus != (bool)GUS || ssi != (bool)SSI2001 || multiio != (bool)MULTIIO || drive_sounds != (bool)drive_sounds_enabled || sound != sound_card_current ||
            voodoo != (bool)voodoo_enabled || dynarec != (bool)cpu_use_dynarec || fdd_type[0] != fdd_get_type(0) ||
            fdd_type[1] != fdd_get_type(1) || mouse != mouse_type || mouse_port != mouse_serial_port || hdd_changed || drives_changed ||
            cdrom_channel != ::cdrom_channel || zip_channel != ::zip_channel || lpt_changed || bios_changed ||
            trw_changed || buses_changed || parts_changed || device_changes.Changed() ||
            tape_to != wxString(audio_connection_get("tape")) || cd_to != wxString(audio_connection_get("cdrom")) ||
            cd_direct != (bool)::cdrom_direct_audio
#ifdef USE_NETWORKING
            || net != network_card_current || macaddr_changed
#endif
        ) {
                if (has_been_inited && !confirm())
                        return;

                savenvr();
                wx_strlcpy(machine_roms_path, roms_folder, sizeof(machine_roms_path));
                if (own_roms && !InstallOwnRoms(name_ctrl->GetValue().Strip(wxString::both)))
                        return;
                ::model = model;
                romset = model_getromset();
                if (bios_changed)
                        custom_bios_set(bios_path.empty() ? NULL : (const char *)bios_path.mb_str(), models[model]->internal_name);
                if (from_trw && trw_changed)
                        trw_save_attribution(trw_board, models[model]->internal_name);
                else if (!from_trw)
                        trw_clear_attribution();
                gfxcard = new_gfx;
                mem_size = mem;
                cpu_manufacturer = cpu_manu;
                cpu = cpu_index;
                fpu_type = fpu;
                GAMEBLASTER = cms;
                GUS = gus;
                MULTIIO = multiio;
                board_io = io;
                SSI2001 = ssi;
                drive_sounds_enabled = drive_sounds;
                sound_card_current = sound;
                voodoo_enabled = voodoo;
                cpu_use_dynarec = dynarec;
                mouse_type = mouse;
                mouse_serial_port = mouse_port;
                for (int n = 0; n < LPT_PORTS; n++)
                        wx_strlcpy(lpt_port_device[n], lpt_device_get_internal_name(lpt[n]), sizeof(lpt_port_device[n]));
                audio_connection_set("tape", tape_to.mb_str());
                audio_connection_set("cdrom", cd_to.mb_str());
                ::cdrom_direct_audio = cd_direct;
#ifdef USE_NETWORKING
                network_card_current = net;
                wx_config_set_string(CFG_MACHINE, NULL, "macaddr", new_macaddr.mb_str());
#endif
                fdd_set_type(0, fdd_type[0]);
                fdd_set_type(1, fdd_type[1]);
                wx_strlcpy(hdd_controller_name, new_hdd, sizeof(hdd_controller_name));
                for (int c = 0; c < NUM_DRIVES; c++) {
                        hdc[c].spt = drives[c].spt;
                        hdc[c].hpc = drives[c].hpc;
                        hdc[c].tracks = drives[c].cyl;
                        wx_strlcpy(ide_fn[c], drives[c].fn, sizeof(ide_fn[c]));
                }
                ::cdrom_channel = cdrom_channel;
                ::zip_channel = zip_channel;
                for (int k = 0; k < BOARD_PART_KINDS; k++)
                        board_part_set(k, board_parts[k].mb_str());
                device_changes.Apply();

                if (has_been_inited) {
                        /* The emulation thread, though paused, still answers MCP calls. */
                        emulation_lock();
                        mem_alloc();
                        loadbios();
                        resetpchard();
                        emulation_unlock();
                }
        }

        /* Where each card sits. */
        wx_config_free_section(CFG_MACHINE, SLOTS_SECTION);
        for (int c = 0; c < CAT_COUNT; c++)
                if (CardPresent((Category)c) && slot_of[c] >= 0)
                        wx_config_set_int(CFG_MACHINE, SLOTS_SECTION, CategoryKey((Category)c), slot_of[c] + 1);
        if (layout.backplane)
                wx_config_set_string(CFG_MACHINE, SLOTS_SECTION, BACKPLANE_KEY,
                                     layout.slots.empty() ? "none" : board_layout_to_string(layout).c_str());
        for (const auto &kv : buses)
                wx_config_set_string(CFG_MACHINE, SLOTS_SECTION, kv.first.mb_str(), kv.second.mb_str());

        machine_media_set(media);

        video_speed = video_speed_sel - 1;
        enable_sync = sync;

        emulation_lock();
        cpu_manufacturer = cpu_manu;
        cpu = cpu_index;
        cpu_set();

        cpu_waitstates = waitstates;
        cpu_update_waitstates();
        emulation_unlock();

        ::cd_speed = cd_speed;
        cd_set_speed(::cd_speed);
        ::cd_write_pacing = cd_write_pacing;
        ::cd_model = cd_get_model(cd_model);
        cd_set_model(::cd_model);

        joystick_type = joystick;
        wx_strlcpy(joystick_port, joy_port.mb_str(), sizeof(joystick_port));

        /* The media moved on the Files page; in a running machine they go into its drives. */
        for (int c = 0; c < 2; c++)
                if (disc_fn[c] != wxString(discfns[c])) {
                        if (has_been_inited)
                                disc_close(c);
                        wx_strlcpy(discfns[c], disc_fn[c], sizeof(discfns[c]));
                        if (has_been_inited && discfns[c][0]) {
                                char fn[sizeof(discfns[c])];
                                wx_strlcpy(fn, disc_fn[c], sizeof(fn));
                                disc_load(c, fn);
                        }
                }
        if (cd_image != wxString(image_path)) {
                if (has_been_inited && ::cdrom_drive == CDROM_IMAGE && !cd_image.empty())
                        wx_load_cdrom_image(cd_image);
                else
                        wx_strlcpy(image_path, cd_image, sizeof(image_path));
        }
        if (tape_file != wxString(tape_deck_configured_path())) {
                if (tape_file.empty())
                        tape_deck_eject();
                else if (tape_deck_load(tape_file.mb_str()))
                        tape_deck_set_missing(tape_file.mb_str());
        }

        if (has_been_inited)
                saveconfig(NULL);

        speedchanged();

        gameport_attach_joystick();
}

void ConfigDialog::OnOk(wxCommandEvent &event) {
        if (!Validate())
                return;
        Save();
        pauseEmulation = 0;
        EndModal(wxID_OK);
}

void ConfigDialog::OnCancel(wxCommandEvent &event) {
        pauseEmulation = 0;
        EndModal(wxID_CANCEL);
}

bool ConfigDialog::Open(wxWindow *parent, wxString &name, bool is_new, NameCheck check_name, const wxString &cfg_path) {
        ConfigDialog dlg(parent, name, is_new, false, check_name, cfg_path, false);
        if (dlg.ShowModal() != wxID_OK)
                return false;
        name = dlg.name_ctrl->GetValue().Strip(wxString::both);
        return true;
}

bool ConfigDialog::Open(wxWindow *parent, bool show_files) {
        ConfigDialog dlg(parent, wxString(config_name), false, true, NameCheck(), wxString(config_file_default), show_files);
        return dlg.ShowModal() == wxID_OK;
}
