#include "wx-machineinfo.h"
#include "wx-trw.h"

#include <wx/filename.h>

extern "C" {
#include "ibm.h"
#include "config.h"
#include "cpu.h"
#include "mem_bios.h"
#include "fdd.h"
#include "gameport.h"
#include "hdd.h"
#include "hdd_hostdisk.h"
#include "ide.h"
#include "lpt.h"
#include "model.h"
#include "board_io.h"
#include "serial.h"
#include "multiio.h"
#include "mouse.h"
#include "nethandler.h"
#include "scsi_cd.h"
#include "sound.h"
#include "video.h"
#include "cdrom-image.h"
#include "smp.h"
}

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

wxString wx_floppy_type_name(int type) {
        static const char *names[] = {"None",       "5.25\" 360k", "5.25\" 1.2M",        "5.25\" 1.2M Dual RPM",
                                      "3.5\" 720k", "3.5\" 1.44M", "3.5\" 1.44M 3-Mode", "3.5\" 2.88M"};
        if (type < 0 || type >= (int)ARRAY_LEN(names))
                return "Unknown";
        return names[type];
}

wxString wx_machine_model_name() { return wxString(model_getname()); }

wxString wx_machine_cpu_name() {
        MODEL *m = models[model];
        if (!m || cpu_manufacturer < 0 || cpu_manufacturer >= 5 || !m->cpu[cpu_manufacturer].cpus)
                return "Unknown";
        wxString name(m->cpu[cpu_manufacturer].cpus[cpu].name);
        if (smp_cpus > 1)
                return wxString::Format(L"%d \u00d7 ", smp_cpus) + name;
        return name;
}

static wxString fpu_name() {
        for (int c = 0;; c++) {
                const char *name = fpu_get_name_from_index(model, cpu_manufacturer, cpu, c);
                if (!name)
                        break;
                if (fpu_get_type_from_index(model, cpu_manufacturer, cpu, c) == fpu_type)
                        return name;
        }
        return "None";
}

wxString wx_machine_memory() {
        if (mem_size >= 1024 && !(mem_size & 1023))
                return wxString::Format("%d MB", mem_size / 1024);
        return wxString::Format("%d KB", mem_size);
}

wxString wx_machine_video_name() { return wxString(video_card_getname(video_old_to_new(gfxcard))); }

wxString wx_machine_sound_name() { return wxString(sound_card_getname(sound_card_current)); }

static wxString hdd_controller_display_name() {
        for (int c = 0;; c++) {
                char *s = hdd_controller_get_name(c);
                if (!s || !s[0])
                        break;
                if (!strcmp(hdd_controller_get_internal_name(c), hdd_controller_name))
                        return s;
        }
        return hdd_controller_name;
}

static wxString lpt_display_name(int port) {
        for (int c = 0; lpt_device_get_name(c); c++)
                if (!strcmp(lpt_port_device[port], lpt_device_get_internal_name(c)))
                        return lpt_device_get_name(c);
        return "None";
}

static wxString disk_size(int i) {
        long long bytes = (long long)hdc[i].spt * hdc[i].hpc * hdc[i].tracks * 512;
        if (bytes <= 0)
                return wxEmptyString;
        if (bytes >= 1024LL * 1024 * 1024)
                return wxString::Format("%.1f GB", bytes / (1024.0 * 1024 * 1024));
        return wxString::Format("%lld MB", bytes / (1024 * 1024));
}

static wxString channel_name(int channel) {
        static const char *names[] = {"Primary master", "Primary slave", "Secondary master", "Secondary slave",
                                      "Tertiary master", "Tertiary slave", "Quaternary master"};
        if (hdd_controller_current_is_scsi())
                return wxString::Format("SCSI ID %d", channel);
        if (channel >= 0 && channel < (int)ARRAY_LEN(names))
                return names[channel];
        return wxString::Format("Channel %d", channel);
}

static wxString cdrom_media() {
        if (cdrom_drive == CDROM_IMAGE)
                return image_path[0] ? wxFileName(image_path).GetFullName() : wxString("Empty");
        if (cdrom_drive > 0) {
#ifdef _WIN32
                return wxString::Format("Host drive %c:", cdrom_drive);
#else
                return "Host drive";
#endif
        }
        return "Empty";
}

std::vector<MachineInfoSection> wx_machine_info() {
        std::vector<MachineInfoSection> sections;

        MachineInfoSection system = {"System", "BITMAP_MOTHERBOARD", {}};
        system.items.push_back({"Model", wx_machine_model_name()});
        system.items.push_back({"CPU", wx_machine_cpu_name()});
        system.items.push_back({"FPU", fpu_name()});
        system.items.push_back({"Memory", wx_machine_memory()});
        if (custom_bios_active())
                system.items.push_back({"BIOS", wxString(custom_bios_path)});
        system.items.push_back({"Dynamic recompiler", cpu_use_dynarec ? "Enabled" : "Disabled"});
        sections.push_back(system);

        MachineInfoSection display = {"Display", "BITMAP_VIDEO", {}};
        display.items.push_back({"Video card", wx_machine_video_name()});
        if (voodoo_enabled)
                display.items.push_back({"3D accelerator", "3dfx Voodoo"});
        sections.push_back(display);

        MachineInfoSection storage = {"Storage", "BITMAP_HARDDISK", {}};
        for (int i = 0; i < 2; i++) {
                int type = fdd_get_type(i);
                if (type > 0)
                        storage.items.push_back({wxString::Format("Floppy %c:", 'A' + i), wx_floppy_type_name(type)});
        }
        storage.items.push_back({"Controller", hdd_controller_display_name()});
        bool mfm = hdd_controller_current_is_mfm();
        int num_hdds = mfm ? 2 : (hdd_controller_current_is_scsi() ? 7 : 4);
        for (int i = 0; i < num_hdds; i++) {
                if (!mfm && i == cdrom_channel && cdrom_drive >= 0) {
                        storage.items.push_back({channel_name(i), wxString::Format("CD-ROM (%s)", cdrom_media())});
                } else if (!mfm && i == zip_channel) {
                        storage.items.push_back({channel_name(i), "ZIP drive"});
                } else if (ide_fn[i][0]) {
                        wxString value = wxFileName(ide_fn[i]).GetFullName();
                        if (hostdisk_is_device_path(ide_fn[i]))
                                value = wxString::Format("Card in %s", value);
                        wxString size = disk_size(i);
                        if (!size.empty())
                                value += " (" + size + ")";
                        storage.items.push_back({mfm ? wxString::Format("Drive %d", i) : channel_name(i), value});
                }
        }
        sections.push_back(storage);

        MachineInfoSection audio = {"Audio", "BITMAP_SOUND", {}};
        audio.items.push_back({"Sound card", wx_machine_sound_name()});
        wxString extras;
        if (GAMEBLASTER)
                extras += "Game Blaster, ";
        if (GUS)
                extras += "Gravis UltraSound, ";
        if (SSI2001)
                extras += "SSI-2001, ";
        if (!extras.empty())
                audio.items.push_back({"Additional", extras.Left(extras.length() - 2)});
        sections.push_back(audio);

#ifdef USE_NETWORKING
        MachineInfoSection network = {"Network", "BITMAP_NETWORK", {}};
        network.items.push_back({"Adapter", network_card_getname(network_card_current)});
        sections.push_back(network);
#endif

        MachineInfoSection ports = {"Peripherals", "BITMAP_PORT", {}};
        char *mouse = mouse_get_name(mouse_type);
        ports.items.push_back({"Mouse", mouse ? wxString(mouse) : wxString("None")});
        bool serial_mouse = (mouse_get_type(mouse_type) & MOUSE_TYPE_IF_MASK) == MOUSE_TYPE_SERIAL;
        /* The board's serial ports, then the multi-I/O card's. */
        for (int n = 0; n < SERIAL_PORTS && (n < multiio_board_serial || multiio_serial_port(n)); n++) {
                SERIAL *port = serial_port(n);
                wxString label = wxString::Format("Serial port %d", n + 1);
                label += port->addr ? wxString::Format(" (%03Xh, IRQ %d%s)", port->addr, port->irq,
                                                       multiio_serial_port(n) ? ", multi-I/O card" : "")
                                    : wxString(" (off)");
                ports.items.push_back({label, serial_mouse && mouse_serial_port == n && mouse ? wxString(mouse) : wxString("None")});
        }
        /* The keyboard controller's connectors. */
        int keyboard = board_io_keyboard_port(&board_io, model_keyboard_port(model));
        if (keyboard != BOARD_KEYBOARD_NONE)
                ports.items.push_back({keyboard == BOARD_KEYBOARD_PS2  ? "PS/2 keyboard port"
                                       : keyboard == BOARD_KEYBOARD_AT ? "AT keyboard port"
                                       : keyboard == BOARD_KEYBOARD_XT ? "XT keyboard port"
                                                                       : "Keyboard port",
                                       "Keyboard"});
        if (board_io_ps2_mouse_port(&board_io, (models[model]->flags & MODEL_PS2) != 0))
                ports.items.push_back({"PS/2 mouse port", (mouse_get_type(mouse_type) & MOUSE_TYPE_IF_MASK) == MOUSE_TYPE_PS2 && mouse
                                                                  ? wxString(mouse)
                                                                  : wxString("None")});
        char *joystick = joystick_get_name(joystick_type);
        const char *place;
        uint16_t base;
        int plugged;
        for (int n = 0; gameport_get(n, &place, &base, &plugged); n++) {
                wxString where = !strcmp(place, GAMEPORT_BOARD)   ? wxString()
                                 : !strcmp(place, GAMEPORT_GUS) ? wxString(", Gravis UltraSound")
                                 : !strcmp(place, GAMEPORT_IO)  ? wxString(", multi-I/O card")
                                                                : wxString(", sound card");
                ports.items.push_back({wxString::Format("Game port (%03Xh%s)", base, where),
                                       plugged && joystick ? wxString(joystick) : wxString("None")});
        }
        /* The board's parallel ports, by connector, at the address each one has now; then the card's. */
        for (int n = 0; n < LPT_PORTS && (n < multiio_board_parallel || multiio_parallel_port(n)); n++) {
                uint16_t addr = lpt_port_addr(n);
                wxString label = addr ? wxString::Format("Parallel port %d (%03Xh%s)", n + 1, addr,
                                                         multiio_parallel_port(n) ? ", multi-I/O card" : "")
                                      : wxString::Format("Parallel port %d (off)", n + 1);
                ports.items.push_back({label, lpt_display_name(n)});
        }
        sections.push_back(ports);

        char *board = config_get_string(CFG_MACHINE, (char *)TRW_CONFIG_SECTION, (char *)"board", NULL);
        if (board && board[0]) {
                MachineInfoSection trw = {"Motherboard source", "BITMAP_MOTHERBOARD", {}};
                trw.items.push_back({"Board", wxString::FromUTF8(board)});
                char *url = config_get_string(CFG_MACHINE, (char *)TRW_CONFIG_SECTION, (char *)"url", NULL);
                if (url)
                        trw.items.push_back({"Page", wxString::FromUTF8(url)});
                trw.items.push_back({"Credit", "Board data from The Retro Web, " TRW_LICENSE_NAME " (" TRW_LICENSE_URL ")"});
                sections.push_back(trw);
        }

        return sections;
}

wxString wx_machine_instance_name(const wxString &config_path) {
        wxFileName fn(config_path);
        fn.Normalize(wxPATH_NORM_ABSOLUTE | wxPATH_NORM_DOTS);
        wxString path = fn.GetFullPath();
#ifdef _WIN32
        path.MakeLower();
#endif
        /* FNV-1a over the path: the name must be usable as a mutex/lock file name. */
        unsigned long long hash = 1469598103934665603ULL;
        wxScopedCharBuffer utf8 = path.utf8_str();
        for (const char *p = utf8.data(); *p; p++) {
                hash ^= (unsigned char)*p;
                hash *= 1099511628211ULL;
        }
        return wxString::Format("PCem-%s-%016llx", wxGetUserId(), hash);
}

wxString wx_machine_pid_file(const wxString &config_path) {
        return wxFileName(wxFileName::GetTempDir(), wx_machine_instance_name(config_path) + ".pid").GetFullPath();
}
