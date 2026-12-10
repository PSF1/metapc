#ifndef _PCEM_WX_DEVICECONFIG_H_
#define _PCEM_WX_DEVICECONFIG_H_

#include "wx-utils.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

struct device_t;
struct device_config_t;

class DeviceConfigDialog : public wxDialog {
    public:
        static void Open(wxWindow *parent, struct device_t *device);
        DeviceConfigDialog(wxWindow *parent, device_t *device);

    private:
        struct Entry {
                device_config_t *config;
                wxCheckBox *check;
                wxComboBox *combo;
                wxSlider *slider;
        };

        device_t *device;
        std::vector<Entry> entries;

        const char *Section(device_config_t *config);
        int GetValue(device_config_t *config);
        int GetNewValue(const Entry &entry);
        void OnOk(wxCommandEvent &event);
};

/* A slider for a CONFIG_SLIDER setting, with its value shown beside it; calls changed with
   each new value. */
wxSizer *device_config_slider(wxWindow *parent, device_config_t *config, int value, wxSlider **slider_out,
                              std::function<void(int)> changed);

/* Settings of devices changed in a panel but not yet saved, by section and name. */
class DeviceConfigChanges {
    public:
        /* The value a setting has: the changed one, else the saved one. */
        int Get(device_t *device, device_config_t *config) const;
        void Set(device_t *device, device_config_t *config, int value);
        /* Whether any setting differs from the saved one. */
        bool Changed() const;
        /* Writes the changes to the loaded configuration. */
        void Apply();

    private:
        struct Value {
                const char *section; /* NULL for a global setting (MIDI device) */
                std::string name;
                int value;
                int def; /* what the device reads while the setting is not saved */
        };
        std::map<std::string, Value> values;

        static const char *Section(device_t *device, device_config_t *config);
        static std::string Key(device_t *device, device_config_t *config);
};

/* The settings of a device, in a panel of their own: changes go to a DeviceConfigChanges. */
class DeviceConfigPanel : public wxPanel {
    public:
        /* changed, if given, is called after each setting changes (the settings tree shows some of them). */
        DeviceConfigPanel(wxWindow *parent, device_t *device, DeviceConfigChanges &changes,
                          std::function<void()> changed = nullptr);
        /* Whether the device has settings to show. */
        static bool HasSettings(device_t *device);
};

#endif /* _PCEM_WX_DEVICECONFIG_H_ */
