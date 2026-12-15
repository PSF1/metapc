#include "wx-deviceconfig.h"
#include "wx-config.h"

#include <algorithm>
#include <vector>

#include <wx/slider.h>

extern "C" {
#include "ibm.h"
#include "sdl2-emu.h"
#include "device.h"
#include "plat-midi.h"
}

static wxString slider_text(device_config_t *config, int value) {
        if (value == 0 && config->selection[0].value == 0)
                return "Off";
        return wxString::Format("%d%s", value, config->selection[0].description);
}

wxSizer *device_config_slider(wxWindow *parent, device_config_t *config, int value, wxSlider **slider_out,
                              std::function<void(int)> changed) {
        int lo = config->selection[0].value, hi = config->selection[1].value;
        value = std::max(lo, std::min(hi, value));
        wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
        wxSlider *slider = new wxSlider(parent, wxID_ANY, value, lo, hi, wxDefaultPosition, parent->FromDIP(wxSize(180, -1)));
        slider->SetPageSize(std::max(1, (hi - lo) / 8));
        /* Wide enough for the longest value, so the slider does not move as the text changes. */
        wxStaticText *label = new wxStaticText(parent, wxID_ANY, slider_text(config, hi));
        label->SetMinSize(label->GetBestSize());
        label->SetLabel(slider_text(config, value));
        row->Add(slider, 1, wxALIGN_CENTER_VERTICAL);
        row->Add(label, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, parent->FromDIP(6));
        slider->Bind(wxEVT_SLIDER, [slider, label, config, changed](wxCommandEvent &) {
                int v = slider->GetValue();
                label->SetLabel(slider_text(config, v));
                changed(v);
        });
        if (slider_out)
                *slider_out = slider;
        return row;
}

DeviceConfigDialog::DeviceConfigDialog(wxWindow *parent, device_t *device) : wxDialog(parent, wxID_ANY, "Device Configuration"),
                                       device(device) {
        wxFlexGridSizer *root = new wxFlexGridSizer(0, 1, 0, 0);
        root->SetFlexibleDirection(wxBOTH);
        root->SetNonFlexibleGrowMode(wxFLEX_GROWMODE_SPECIFIED);
        SetSizer(root);

        wxFlexGridSizer *sizer = new wxFlexGridSizer(0, 2, 0, 0);
        sizer->SetFlexibleDirection(wxBOTH);
        sizer->SetNonFlexibleGrowMode(wxFLEX_GROWMODE_SPECIFIED);
        sizer->AddGrowableCol(1);
        root->Add(sizer, 1, wxEXPAND, 5);

        for (device_config_t *config = device->config; config->type != -1; config++) {
                Entry entry = {config, NULL, NULL, NULL};

                switch (config->type) {
                case CONFIG_BINARY:
                        entry.check = new wxCheckBox(this, wxID_ANY, config->description);
                        entry.check->SetValue(GetValue(config) != 0);
                        sizer->Add(0, 0, 1, wxEXPAND, 5);
                        sizer->Add(entry.check, 0, wxALL, 5);
                        break;

                case CONFIG_SELECTION:
                case CONFIG_MIDI: {
                        int num_midi = midi_get_num_devs();
                        if (config->type == CONFIG_MIDI && num_midi == 0)
                                continue;

                        sizer->Add(new wxStaticText(this, wxID_ANY, wxString::Format("%s:", config->description)), 0,
                                   wxALL | wxALIGN_CENTER_VERTICAL, 5);
                        wxBoxSizer *comboSizer = new wxBoxSizer(wxHORIZONTAL);
                        sizer->Add(comboSizer, 1, wxEXPAND, 5);
                        entry.combo = new wxComboBox(this, wxID_ANY);
                        entry.combo->SetEditable(false);
                        comboSizer->Add(entry.combo, 1, wxALL, 5);

                        int value = GetValue(config);
                        if (config->type == CONFIG_SELECTION) {
                                for (int c = 0; config->selection[c].description[0]; c++) {
                                        entry.combo->Append(config->selection[c].description);
                                        if (value == config->selection[c].value)
                                                entry.combo->SetSelection(c);
                                }
                        } else {
                                for (int c = 0; c < num_midi; c++) {
                                        char s[100];
                                        midi_get_dev_name(c, s);
                                        entry.combo->Append(s);
                                        if (value == c)
                                                entry.combo->SetSelection(c);
                                }
                        }
                        break;
                }

                case CONFIG_SLIDER:
                        sizer->Add(new wxStaticText(this, wxID_ANY, wxString::Format("%s:", config->description)), 0,
                                   wxALL | wxALIGN_CENTER_VERTICAL, 5);
                        sizer->Add(device_config_slider(this, config, GetValue(config), &entry.slider, [](int) {}), 1,
                                   wxEXPAND | wxALL, 5);
                        break;

                default:
                        continue;
                }

                entries.push_back(entry);
        }

        wxBoxSizer *okCancelSizer = new wxBoxSizer(wxHORIZONTAL);
        root->Add(okCancelSizer, 1, wxEXPAND, 5);
        okCancelSizer->Add(0, 0, 1, wxEXPAND, 5);
        okCancelSizer->Add(new wxButton(this, wxID_OK), 0, wxALL, 5);
        okCancelSizer->Add(new wxButton(this, wxID_CANCEL), 0, wxALL, 5);

        Bind(wxEVT_BUTTON, &DeviceConfigDialog::OnOk, this, wxID_OK);
        Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { EndModal(wxID_CANCEL); }, wxID_CANCEL);

        Fit();
}

const char *DeviceConfigDialog::Section(device_config_t *config) { return config->type == CONFIG_MIDI ? NULL : device->name; }

int DeviceConfigDialog::GetValue(device_config_t *config) {
        return wx_config_get_int(CFG_MACHINE, Section(config), config->name, config->default_int);
}

int DeviceConfigDialog::GetNewValue(const Entry &entry) {
        if (entry.check)
                return entry.check->GetValue();
        if (entry.slider)
                return entry.slider->GetValue();
        int c = entry.combo->GetSelection();
        if (entry.config->type == CONFIG_MIDI)
                return c;
        return entry.config->selection[c > 0 ? c : 0].value;
}

void DeviceConfigDialog::OnOk(wxCommandEvent &event) {
        bool changed = false;
        for (size_t i = 0; i < entries.size(); i++) {
                if (GetNewValue(entries[i]) != GetValue(entries[i].config))
                        changed = true;
        }

        if (!changed || (has_been_inited && !confirm())) {
                EndModal(wxID_CANCEL);
                return;
        }

        for (size_t i = 0; i < entries.size(); i++)
                wx_config_set_int(CFG_MACHINE, Section(entries[i].config), entries[i].config->name, GetNewValue(entries[i]));

        if (has_been_inited) {
                saveconfig(NULL);
                emulation_lock();
                resetpchard();
                emulation_unlock();
        }
        EndModal(wxID_OK);
}

void DeviceConfigDialog::Open(wxWindow *parent, device_t *device) {
        if (!device)
                return;
        DeviceConfigDialog dlg(parent, device);
        dlg.ShowModal();
}

/* ---------------------------------------------------------------- inline settings */

const char *DeviceConfigChanges::Section(device_t *device, device_config_t *config) {
        return config->type == CONFIG_MIDI ? NULL : device->name;
}

std::string DeviceConfigChanges::Key(device_t *device, device_config_t *config) {
        const char *section = Section(device, config);
        return std::string(section ? section : "") + "\n" + config->name;
}

int DeviceConfigChanges::Get(device_t *device, device_config_t *config) const {
        auto it = values.find(Key(device, config));
        if (it != values.end())
                return it->second.value;
        return wx_config_get_int(CFG_MACHINE, Section(device, config), config->name, config->default_int);
}

void DeviceConfigChanges::Set(device_t *device, device_config_t *config, int value) {
        values[Key(device, config)] = {Section(device, config), config->name, value, config->default_int};
}

bool DeviceConfigChanges::Changed() const {
        for (const auto &kv : values) {
                const Value &v = kv.second;
                /* A setting never saved counts as changed only if it differs from what the device reads. */
                if (wx_config_get_int(CFG_MACHINE, v.section, v.name.c_str(), v.def) != v.value)
                        return true;
        }
        return false;
}

void DeviceConfigChanges::Apply() {
        for (const auto &kv : values)
                wx_config_set_int(CFG_MACHINE, kv.second.section, kv.second.name.c_str(), kv.second.value);
}

bool DeviceConfigPanel::HasSettings(device_t *device) {
        if (!device || !device->config)
                return false;
        for (device_config_t *config = device->config; config->type != -1; config++)
                if (config->type == CONFIG_BINARY || config->type == CONFIG_SELECTION || config->type == CONFIG_SLIDER ||
                    (config->type == CONFIG_MIDI && midi_get_num_devs() > 0))
                        return true;
        return false;
}

DeviceConfigPanel::DeviceConfigPanel(wxWindow *parent, device_t *device, DeviceConfigChanges &changes,
                                     std::function<void()> changed)
        : wxPanel(parent, wxID_ANY) {
        wxFlexGridSizer *sizer = new wxFlexGridSizer(0, 2, FromDIP(4), FromDIP(8));
        sizer->AddGrowableCol(1);
        SetSizer(sizer);
        if (!device || !device->config)
                return;

        for (device_config_t *config = device->config; config->type != -1; config++) {
                switch (config->type) {
                case CONFIG_BINARY: {
                        wxCheckBox *check = new wxCheckBox(this, wxID_ANY, config->description);
                        check->SetValue(changes.Get(device, config) != 0);
                        sizer->AddSpacer(0);
                        sizer->Add(check, 0, wxALIGN_CENTER_VERTICAL);
                        check->Bind(wxEVT_CHECKBOX, [device, config, &changes, check, changed](wxCommandEvent &) {
                                changes.Set(device, config, check->GetValue() ? 1 : 0);
                                if (changed)
                                        changed();
                        });
                        break;
                }
                case CONFIG_SELECTION:
                case CONFIG_MIDI: {
                        int num_midi = midi_get_num_devs();
                        if (config->type == CONFIG_MIDI && num_midi == 0)
                                continue;
                        sizer->Add(new wxStaticText(this, wxID_ANY, wxString::Format("%s:", config->description)), 0,
                                   wxALIGN_CENTER_VERTICAL);
                        wxChoice *choice = new wxChoice(this, wxID_ANY);
                        sizer->Add(choice, 1, wxEXPAND);
                        int value = changes.Get(device, config);
                        if (config->type == CONFIG_SELECTION) {
                                for (int c = 0; config->selection[c].description[0]; c++) {
                                        choice->Append(config->selection[c].description);
                                        if (value == config->selection[c].value)
                                                choice->SetSelection(c);
                                }
                        } else {
                                for (int c = 0; c < num_midi; c++) {
                                        char s[100];
                                        midi_get_dev_name(c, s);
                                        choice->Append(s);
                                        if (value == c)
                                                choice->SetSelection(c);
                                }
                        }
                        if (choice->GetSelection() == wxNOT_FOUND && choice->GetCount())
                                choice->SetSelection(0);
                        choice->Bind(wxEVT_CHOICE, [device, config, &changes, choice, changed](wxCommandEvent &) {
                                int c = choice->GetSelection();
                                if (c < 0)
                                        return;
                                changes.Set(device, config, config->type == CONFIG_MIDI ? c : config->selection[c].value);
                                if (changed)
                                        changed();
                        });
                        break;
                }
                case CONFIG_SLIDER:
                        sizer->Add(new wxStaticText(this, wxID_ANY, wxString::Format("%s:", config->description)), 0,
                                   wxALIGN_CENTER_VERTICAL);
                        sizer->Add(device_config_slider(this, config, changes.Get(device, config), NULL,
                                                        [device, config, &changes, changed](int v) {
                                                                changes.Set(device, config, v);
                                                                if (changed)
                                                                        changed();
                                                        }),
                                   1, wxEXPAND);
                        break;
                default:
                        break;
                }
        }
}
