#ifndef _PCEM_WX_CONFIG_H_
#define _PCEM_WX_CONFIG_H_

#include "wx-utils.h"
#include "wx-deviceconfig.h"
#include "wx-hdgeometry.h"
#include "wx-trw.h"
#include "board-layout.h"
extern "C" {
#include "board_io.h"
}

#include <wx/spinctrl.h>
#include <wx/treectrl.h>

#include <stdint.h>

#include <functional>
#include <map>
#include <vector>

#define NUM_DRIVES 7

struct device_t;

extern int has_been_inited;

/* The machine configuration, built around its motherboard: a tree on the left with the machine,
   its board, the board's built-in devices and expansion slots with the cards in them, and the
   devices outside the case; the settings of the item chosen on the right. */
class ConfigDialog : public wxDialog {
    public:
        /* Says what is wrong with a machine name, or nothing if it can be used. */
        typedef std::function<wxString(const wxString &name)> NameCheck;

        /* Sets up a machine of the manager: name is its name, empty for a new machine, and on OK the
           name it is to have. A new machine starts with no motherboard. */
        static bool Open(wxWindow *parent, wxString &name, bool is_new, NameCheck check_name, const wxString &cfg_path);
        /* Sets up the machine that is running (config_name): its name cannot change here. show_files opens it
           on the machine's files. */
        static bool Open(wxWindow *parent, bool show_files = false);
        /* The files the loaded machine names that are not there: a line for each, what it is and its path. */
        static wxArrayString MissingFiles();

    private:
        /* Kinds of card, each a single setting of the emulator: one card of each kind at most. */
        enum Category { CAT_VIDEO, CAT_SOUND, CAT_STORAGE, CAT_NETWORK, CAT_CMS, CAT_GUS, CAT_SSI, CAT_VOODOO, CAT_IO, CAT_COUNT };

        /* A card MetaPC can put in a slot of the board. */
        struct Card {
                Category cat;
                int id; /* video card (new numbering), sound card, hard disk controller, network card; 0 for the rest */
                wxString name;
                device_t *device;
                int buses;
                bool needs_16bit;
        };

        enum NodeKind {
                NODE_MACHINE,
                NODE_BOARD,
                NODE_INT_VIDEO,
                NODE_INT_FLOPPY,
                NODE_FLOPPY,
                NODE_INT_IDE,
                NODE_SLOT,
                NODE_CARD,
                NODE_DRIVE,
                NODE_UNPLACED,
                NODE_PORTS,
                NODE_TAPE,
                NODE_CD_AUDIO,
                NODE_MOUSE,
                NODE_JOYSTICK,
                NODE_SERIAL,
                NODE_KBD_PORTS,
                NODE_FILES
        };

        struct Node : public wxTreeItemData {
                NodeKind kind;
                int index;
                Node(NodeKind kind, int index) : kind(kind), index(index) {}
        };

        struct Drive {
                int spt, hpc, cyl;
                wxString fn;
        };

        ConfigDialog(wxWindow *parent, const wxString &name, bool is_new, bool name_fixed, NameCheck check_name,
                     const wxString &cfg_path, bool show_files);

        /* ---- the machine being set up, saved on OK */
        bool is_new;
        NameCheck check_name;
        int model; /* index in models[], -1 until a board is chosen */
        bool from_trw;
        TrwBoard trw_board;
        /* The board's page read for its BIOS files: being read, or why it could not be */
        bool trw_board_fetching;
        wxString trw_board_error;
        int trw_bios_fetching; /* index in trw_board.bios being downloaded, or -1 */
        TrwLimits limits;
        BoardLayout layout;
        wxString bios_path; /* BIOS image, or empty for the model's own ROM set */
        int own_rom_model;  /* model the user's own ROM files are for, -1 if none */
        std::vector<std::pair<wxString, wxString>> own_rom_files;
        bool use_own_roms;
        int cpu_manu, cpu_index, fpu, mem, waitstates; /* mem in KB */
        /* Chips swapped on the board, by BOARD_PART_* kind: internal names, empty for the model's own. */
        wxString board_parts[2];
        bool dynarec, sync, drive_sounds;
        int gfx; /* old video numbering, GFX_BUILTIN, or NO_VIDEO */
        int video_speed_sel;
        bool voodoo, cms, gus, ssi, multiio;
        board_io_t io; /* the ports the real board has, when known (The Retro Web) */
        int sound;
        wxString hdd; /* hard disk controller, "none" for none */
        int net;
        wxString macaddr;
        int fdd_type[2];
        Drive drives[NUM_DRIVES];
        bool hd_chosen[NUM_DRIVES]; /* made a hard disk here, its image not chosen yet */
        int cdrom_channel, zip_channel, cd_model, cd_speed;
        bool cd_write_pacing; /* a recorder model writes at its speed (else at once) */
        std::vector<int> lpt; /* the device on each parallel port (lpt.h), by its index in the device list */
        int mouse, joystick;
        int mouse_port; /* the serial port a serial mouse is plugged into, from 0 */
        wxString joy_port; /* the game port the joystick is plugged into: a place, as joystick_port */
        wxString tape_to; /* the input the cassette recorder is plugged into (audio_route.h), "" for none */
        wxString cd_to;   /* the input the CD drive's audio goes to, "" for none */
        bool cd_direct;   /* with no card taking it, the machine mixes the CD itself */
        int slot_of[CAT_COUNT]; /* slot of each kind of card, -1 if it has none */
        DeviceConfigChanges device_changes;
        bool hd_changed;
        wxString cfg_path; /* the machine's configuration file; empty if not known */
        /* Media and folders that only the Files page changes (the hard disks are in drives, the BIOS image in
           bios_path): floppies in the drives, the CD image, the tape, the machine's own ROM folder. */
        wxString disc_fn[2], cd_image, tape_file, roms_folder;
        /* The machine's own discs and tapes (machine_media_get), by MachineMediaKind: also on the Files page. */
        std::vector<wxString> media[3];

        /* ---- controls */
        wxTextCtrl *name_ctrl;
        wxTreeCtrl *tree;
        wxScrolledWindow *detail;
        wxString selected_key;
        bool rebuilding;
        wxTreeItemId files_item;

        /* ---- board and cards */
        BoardClass Class() const;
        bool BoardIsAt() const;
        std::vector<Card> AllCards() const;
        bool CardPresent(Category cat) const;
        Card CurrentCard(Category cat) const;
        bool FindCard(Category cat, int id, Card &card) const;
        void SetCard(const Card &card);
        void RemoveCard(Category cat);
        bool Fits(const Card &card, int slot) const;
        void PlaceCards();
        int CardInSlot(int slot) const;
        wxString SlotName(int slot) const;
        static wxString CategoryName(Category cat);
        static const char *CategoryKey(Category cat);

        void LoadFromConfig();
        void LoadSlots();
        void SetLayout(bool saved);
        void SetBackplane(int isa, int pci);
        void ChooseKnownBoard();
        void ChooseTrwBoard();
        void SetBoard(int new_model, bool trw, const TrwBoard *board);
        void ApplyModelDefaults(int old_model);
        void ClampCpu();
        int MaxMemory() const;
        long BiosSize() const;
        bool HasDriveController() const;
        int DriveCount() const;
        wxString DriveName(int drive) const;
        bool StorageIsMfm() const;
        bool StorageIsIde() const;
        bool StorageIsScsi() const;
        device_t *VideoDevice() const;

        /* ---- tree and settings */
        void BuildTree();
        void AddDrives(const wxTreeItemId &parent);
        /* The tree's icons, in its image list. */
        enum TreeIcon {
                ICON_MACHINE,
                ICON_BOARD,
                ICON_VIDEO,
                ICON_SOUND,
                ICON_NETWORK,
                ICON_FLOPPY,
                ICON_FLOPPY_NONE,
                ICON_DRIVE,
                ICON_DRIVE_EMPTY,
                ICON_CDROM,
                ICON_FOLDER,
                ICON_PORT,
                ICON_MOUSE,
                ICON_JOYSTICK,
                ICON_SLOT_ISA8,
                ICON_SLOT_ISA,
                ICON_SLOT_EISA,
                ICON_SLOT_VLB,
                ICON_SLOT_PCI,
                ICON_SLOT_AGP,
                ICON_SLOT_MCA,
                ICON_COUNT
        };
        void CreateTreeIcons();
        int SlotIcon(int slot) const;
        static TreeIcon CardIcon(Category cat);
        wxTreeItemId AddNode(const wxTreeItemId &parent, const wxString &label, TreeIcon icon, NodeKind kind, int index);
        void Select(const wxString &key);
        static wxString Key(NodeKind kind, int index);
        void OnTreeSelection(wxTreeEvent &event);
        void Refresh(bool rebuild_detail);
        void ShowDetail();
        void ShowMachine(wxSizer *s);
        void ShowBoard(wxSizer *s);
        void ShowIntVideo(wxSizer *s);
        void ShowIntFloppy(wxSizer *s);
        void ShowFloppy(wxSizer *s, int drive);
        void ShowIntIde(wxSizer *s);
        void ShowSlot(wxSizer *s, int slot);
        void ShowCard(wxSizer *s, Category cat);
        void ShowDrive(wxSizer *s, int drive);
        void ShowUnplaced(wxSizer *s);
        void ShowPort(wxSizer *s, int port);
        void ShowTape(wxSizer *s);
        void ShowCdAudio(wxSizer *s);
        int LptPorts(uint16_t *addr = nullptr) const;
        wxString PortName(int port) const;
        int TapeCable() const;
        wxString TapePlace() const;
        wxString CdPlace() const;
        bool MoveTapeTo(const wxString &to);
        int SerialPorts(uint16_t *addr = nullptr) const;
        wxString SerialName(int port) const;
        bool MouseIsSerial() const;
        void ShowSerial(wxSizer *s, int port);
        int KeyboardPort() const;
        wxString KeyboardPortName() const;
        bool BoardHasPs2MousePort() const;
        bool MouseIsPs2() const;
        wxString MousePlace() const;
        void ShowKeyboardPort(wxSizer *s, int port);
        void ShowMouse(wxSizer *s);
        /* ---- the machine's files */
        /* A file or folder the machine names, as the settings stand. */
        struct MachineFile {
                wxString label;
                wxString *path;
                bool folder;
                wxString wildcard;
                bool checked; /* false if it is not in use, so it is never missing */
        };
        std::vector<MachineFile> Files();
        static bool FileMissing(const wxString &path, bool checked);
        int MissingCount();
        wxString FilesLabel();
        void ShowFiles(wxSizer *s);
        void ShowMedia(wxSizer *s, int kind);
        /* The board's own ports (machine_lpt_ports, machine_serial_ports): LptPorts and SerialPorts
           count the multi-I/O card's after them. */
        int BoardLptPorts(uint16_t *addr = nullptr) const;
        int BoardSerialPorts(uint16_t *addr = nullptr) const;
        /* A jumper of the multi-I/O card, as the settings stand. */
        int CardSetting(const char *name) const;
        wxString IoCardNotes() const;
        /* The ports of a card that has some, under its node. */
        void AddCardPorts(const wxTreeItemId &card, Category cat);

        /* The machine's game ports, as the settings stand: the motherboard's ("board"), the sound card's
           ("sound"), the Gravis UltraSound's ("gus"). Index n of a NODE_JOYSTICK is GamePortPlaces()[n]. */
        static const char *const *GamePortPlaces();
        bool HasGamePort(int n) const;
        wxString GamePortName(int n) const;
        /* Where the joystick is: its own port, else the first there is (as gameport_attach_joystick does); -1 none. */
        int JoystickAt() const;
        void AddGamePort(const wxTreeItemId &parent, int n);
        void ShowJoystick(wxSizer *s, int n);
        wxStaticText *AddTitle(wxSizer *s, const wxString &title);
        wxStaticText *AddText(wxSizer *s, const wxString &text, bool grey = false);
        void AddDeviceSettings(wxSizer *s, device_t *device, const wxString &heading = "Settings");
        void LimitChoiceWidths(wxWindow *parent);
        void InsertCard(int slot, const Card &card);

        /* ---- drives */
        void DriveNew(int drive);
        void DriveFile(int drive);
        void DriveHostDisk(int drive);
        void CheckHdType(off_t sz, HdGeometryDialog::HdGeometry &g);

        /* ---- saving */
        bool Validate();
        bool InstallOwnRoms(const wxString &machine_name);
        void Save();
        void OnOk(wxCommandEvent &event);
        void OnCancel(wxCommandEvent &event);

        int MouseValid(int type, int model_index) const;
        static wxString NormalizeMacaddr(const wxString &text, bool *valid);
};

#endif /* _PCEM_WX_CONFIG_H_ */
