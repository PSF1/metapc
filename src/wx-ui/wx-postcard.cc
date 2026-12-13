/*
  The POST card panel (Copyright 2026 Pedro A. Pelaez, GPL v2): a diagnostic card like the ISA
  and PCI ones sold to debug real motherboards, plugged into the emulated machine. Two seven
  segment digits show the last code the BIOS wrote to port 80h; LEDs show the power rails, the
  clock, the reset line and the bus activity. Under the card: the BIOS the codes are read for,
  what the code means in its table, how long the POST has been on it, and the codes since the
  last resets, for finding where a board stops or reboots.

  The codes are recorded by the emulation thread (src/post_card.c) whether the panel is shown
  or not.
*/
#include "wx-panels.h"

#include <wx/clipbrd.h>
#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/listctrl.h>

#include <algorithm>

extern "C" {
#include "ibm.h"
#include "post_card.h"
#include "sdl2-emu.h"
}

/* ---------------------------------------------------------------- the card */

enum {
        LED_5V,
        LED_12V,
        LED_M12V,
        LED_RAIL4, /* -5V on ISA, +3.3V on PCI */
        LED_CLK,
        LED_RST,
        LED_BIOS,
        LED_BUS, /* IOW on ISA, FRAME on PCI */
        LED_COUNT
};

/* Segments a..g as bits 0..6 */
static const uint8_t seven_seg_hex[16] = {0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07,
                                          0x7f, 0x6f, 0x77, 0x7c, 0x39, 0x5e, 0x79, 0x71};
#define SEG_DASH 0x40

class PostCardView : public wxWindow {
    public:
        PostCardView(wxWindow *parent) : wxWindow(parent, wxID_ANY), pci(PCI != 0), digits{-1, -1} {
                for (bool &l : leds)
                        l = false;
                SetBackgroundStyle(wxBG_STYLE_PAINT);
                SetInitialSize(FromDIP(wxSize(236, 100)));
                SetMinSize(FromDIP(wxSize(180, 86)));
                Bind(wxEVT_PAINT, &PostCardView::OnPaint, this);
                Bind(wxEVT_SIZE, [this](wxSizeEvent &e) {
                        Refresh();
                        e.Skip();
                });
        }

        /* code < 0: the display is blank (power off) or shows dashes (no code since the reset). */
        void SetState(int code, bool power, const bool new_leds[LED_COUNT]) {
                int d0 = !power ? -1 : (code < 0 ? -2 : (code >> 4));
                int d1 = !power ? -1 : (code < 0 ? -2 : (code & 15));
                bool changed = d0 != digits[0] || d1 != digits[1];
                for (int i = 0; i < LED_COUNT; i++)
                        if (leds[i] != new_leds[i]) {
                                leds[i] = new_leds[i];
                                changed = true;
                        }
                digits[0] = d0;
                digits[1] = d1;
                if (changed)
                        Refresh(false);
        }

        bool IsPci() const { return pci; }

    private:
        bool pci;
        int digits[2]; /* 0-15, -1 blank, -2 dash */
        bool leds[LED_COUNT];

        static wxGraphicsPath HSeg(wxGraphicsContext *gc, double x0, double x1, double y, double t, double slant, double base) {
                wxGraphicsPath p = gc->CreatePath();
                auto pt = [&](double x, double yy, bool first) {
                        double sx = x + (base - yy) * slant;
                        if (first)
                                p.MoveToPoint(sx, yy);
                        else
                                p.AddLineToPoint(sx, yy);
                };
                pt(x0, y, true);
                pt(x0 + t / 2, y - t / 2, false);
                pt(x1 - t / 2, y - t / 2, false);
                pt(x1, y, false);
                pt(x1 - t / 2, y + t / 2, false);
                pt(x0 + t / 2, y + t / 2, false);
                p.CloseSubpath();
                return p;
        }

        static wxGraphicsPath VSeg(wxGraphicsContext *gc, double x, double y0, double y1, double t, double slant, double base) {
                wxGraphicsPath p = gc->CreatePath();
                auto pt = [&](double xx, double y, bool first) {
                        double sx = xx + (base - y) * slant;
                        if (first)
                                p.MoveToPoint(sx, y);
                        else
                                p.AddLineToPoint(sx, y);
                };
                pt(x, y0, true);
                pt(x + t / 2, y0 + t / 2, false);
                pt(x + t / 2, y1 - t / 2, false);
                pt(x, y1, false);
                pt(x - t / 2, y1 - t / 2, false);
                pt(x - t / 2, y0 + t / 2, false);
                p.CloseSubpath();
                return p;
        }

        void DrawDigit(wxGraphicsContext *gc, double x, double y, double w, double h, int value) {
                uint8_t mask = value >= 0 ? seven_seg_hex[value & 15] : (value == -2 ? SEG_DASH : 0);
                double t = w * 0.2, gap = t * 0.12, slant = 0.08, base = y + h;
                double left = x + t / 2, right = x + w - t / 2, top = y + t / 2, mid = y + h / 2, bottom = y + h - t / 2;
                wxGraphicsPath seg[7] = {
                        HSeg(gc, left + gap, right - gap, top, t, slant, base),      /* a */
                        VSeg(gc, right, top + gap, mid - gap, t, slant, base),       /* b */
                        VSeg(gc, right, mid + gap, bottom - gap, t, slant, base),    /* c */
                        HSeg(gc, left + gap, right - gap, bottom, t, slant, base),   /* d */
                        VSeg(gc, left, mid + gap, bottom - gap, t, slant, base),     /* e */
                        VSeg(gc, left, top + gap, mid - gap, t, slant, base),        /* f */
                        HSeg(gc, left + gap, right - gap, mid, t, slant, base),      /* g */
                };
                for (int i = 0; i < 7; i++) {
                        bool on = mask & (1 << i);
                        if (on) {
                                gc->SetPen(wxPen(wxColour(255, 60, 40, 70), std::max(1.0, t * 0.7)));
                                gc->SetBrush(wxBrush(wxColour(255, 48, 32)));
                                gc->StrokePath(seg[i]);
                        } else {
                                gc->SetPen(*wxTRANSPARENT_PEN);
                                gc->SetBrush(wxBrush(wxColour(58, 14, 12)));
                        }
                        gc->FillPath(seg[i]);
                }
                /* the decimal point, never lit */
                gc->SetPen(*wxTRANSPARENT_PEN);
                gc->SetBrush(wxBrush(wxColour(58, 14, 12)));
                gc->DrawEllipse(x + w + t * 0.15, y + h - t * 0.9, t * 0.8, t * 0.8);
        }

        void DrawLed(wxGraphicsContext *gc, double cx, double cy, double r, const wxColour &on_colour, bool on,
                     const wxString &label, const wxFont &font) {
                wxColour off(on_colour.Red() / 5, on_colour.Green() / 5, on_colour.Blue() / 5);
                if (on) {
                        gc->SetPen(*wxTRANSPARENT_PEN);
                        gc->SetBrush(wxBrush(wxColour(on_colour.Red(), on_colour.Green(), on_colour.Blue(), 70)));
                        gc->DrawEllipse(cx - r * 1.9, cy - r * 1.9, r * 3.8, r * 3.8);
                }
                gc->SetPen(wxPen(wxColour(10, 10, 10), 1));
                gc->SetBrush(wxBrush(on ? on_colour : off));
                gc->DrawEllipse(cx - r, cy - r, r * 2, r * 2);
                if (on) {
                        gc->SetPen(*wxTRANSPARENT_PEN);
                        gc->SetBrush(wxBrush(wxColour(255, 255, 255, 150)));
                        gc->DrawEllipse(cx - r * 0.5, cy - r * 0.6, r * 0.6, r * 0.5);
                }
                gc->SetFont(font, wxColour(235, 235, 220));
                double tw, th;
                gc->GetTextExtent(label, &tw, &th);
                gc->DrawText(label, cx + r * 1.8, cy - th / 2);
        }

        void OnPaint(wxPaintEvent &) {
                wxAutoBufferedPaintDC dc(this);
                dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
                dc.Clear();
                wxGraphicsContext *gc = wxGraphicsContext::Create(dc);
                if (!gc)
                        return;
                wxSize size = GetClientSize();
                double W = size.x, H = size.y;
                double fh = std::max(6.0, H * 0.075);
                double finger_h = H * 0.12;
                double pcb_bottom = H - finger_h - 1;
                double bracket_w = W * 0.035;

                wxColour pcb = pci ? wxColour(28, 72, 120) : wxColour(24, 96, 54);
                wxColour pcb_edge = pci ? wxColour(18, 48, 84) : wxColour(14, 64, 34);
                wxColour silk(235, 235, 220);

                /* the bracket, at the left end */
                gc->SetPen(wxPen(wxColour(120, 124, 130), 1));
                gc->SetBrush(wxBrush(wxColour(186, 190, 196)));
                gc->DrawRectangle(1, 1, bracket_w, H - 2);
                gc->SetBrush(wxBrush(wxColour(150, 154, 160)));
                gc->DrawRectangle(1, 1, bracket_w * 2.2, H * 0.05);

                /* the board */
                double bx = bracket_w + 2, by = H * 0.06;
                gc->SetPen(wxPen(pcb_edge, 1.5));
                gc->SetBrush(wxBrush(pcb));
                gc->DrawRoundedRectangle(bx, by, W - bx - 2, pcb_bottom - by, 3);

                /* the edge connector: ISA 8-bit, one section; PCI, with its key */
                double fx0, fx1, key0 = -1, key1 = -1;
                if (pci) {
                        fx0 = W * 0.30;
                        fx1 = W * 0.94;
                        key0 = W * 0.41;
                        key1 = W * 0.44;
                } else {
                        fx0 = W * 0.14;
                        fx1 = W * 0.86;
                }
                gc->SetPen(wxPen(pcb_edge, 1.5));
                gc->SetBrush(wxBrush(pcb));
                gc->DrawRectangle(fx0 - 2, pcb_bottom - 2, fx1 - fx0 + 4, finger_h + 1);
                double pitch = std::max(3.0, W * (pci ? 0.016 : 0.02));
                gc->SetPen(*wxTRANSPARENT_PEN);
                gc->SetBrush(wxBrush(wxColour(214, 170, 64)));
                for (double x = fx0 + 1; x + pitch * 0.6 <= fx1; x += pitch) {
                        if (key0 >= 0 && x + pitch * 0.6 > key0 && x < key1)
                                continue;
                        gc->DrawRectangle(x, pcb_bottom + 1, pitch * 0.6, finger_h - 3);
                }
                if (key0 >= 0) {
                        gc->SetBrush(wxBrush(GetParent()->GetBackgroundColour()));
                        gc->DrawRectangle(key0, pcb_bottom - 1, key1 - key0, finger_h + 2);
                }

                wxFont font = GetFont();
                font.SetPixelSize(wxSize(0, (int)fh));
                wxFont bold = font.Bold();

                /* silkscreen */
                gc->SetFont(bold, silk);
                gc->DrawText(pci ? "PCI POST CARD" : "ISA POST CARD", bx + W * 0.04, by + H * 0.035);
                gc->SetFont(font, silk);
                wxString port = "PORT 80h";
                double tw, th;
                gc->GetTextExtent(port, &tw, &th);
                gc->DrawText(port, W - tw - W * 0.05, by + H * 0.035);

                /* the display: two digits behind a dark window */
                double dx = bx + W * 0.05, dy = H * 0.24, dh = H * 0.46, dw = dh * 0.56;
                double win_w = dw * 2 + dw * 0.9;
                gc->SetPen(wxPen(wxColour(0, 0, 0), 1));
                gc->SetBrush(wxBrush(wxColour(22, 8, 8)));
                gc->DrawRoundedRectangle(dx - dw * 0.25, dy - dh * 0.1, win_w, dh * 1.2, 2);
                DrawDigit(gc, dx, dy, dw, dh, digits[0]);
                DrawDigit(gc, dx + dw * 1.25, dy, dw, dh, digits[1]);

                /* a latch and a decoder, for looks */
                double cx = dx - dw * 0.2, cy = dy + dh * 1.2 + H * 0.04, cw = win_w * 0.5, ch = H * 0.09;
                for (int i = 0; i < 2; i++) {
                        double x = cx + i * (cw + W * 0.02);
                        gc->SetPen(wxPen(wxColour(170, 170, 170), 1));
                        for (int p = 0; p < 6; p++) {
                                double px = x + cw * (p + 0.5) / 6;
                                gc->StrokeLine(px, cy - 1.5, px, cy + ch + 1.5);
                        }
                        gc->SetPen(*wxTRANSPARENT_PEN);
                        gc->SetBrush(wxBrush(wxColour(26, 26, 28)));
                        gc->DrawRectangle(x, cy, cw, ch);
                }

                /* the LEDs, two columns */
                static const char *isa_labels[LED_COUNT] = {"+5V", "+12V", "-12V", "-5V", "CLK", "RST", "BIOS", "IOW"};
                static const char *pci_labels[LED_COUNT] = {"+5V", "+12V", "-12V", "+3V3", "CLK", "RST", "BIOS", "FRAME"};
                const char **labels = pci ? pci_labels : isa_labels;
                static const wxColour colours[LED_COUNT] = {
                        wxColour(60, 230, 80), wxColour(60, 230, 80), wxColour(60, 230, 80), wxColour(60, 230, 80),
                        wxColour(255, 200, 40), wxColour(255, 50, 40), wxColour(255, 200, 40), wxColour(80, 160, 255)};
                double lx0 = dx - dw * 0.25 + win_w + W * 0.07, ly0 = H * 0.27, col_w = W * 0.2, row_h = H * 0.135;
                double r = std::max(2.0, H * 0.035);
                for (int i = 0; i < LED_COUNT; i++) {
                        int col = i / 4, row = i % 4;
                        DrawLed(gc, lx0 + col * col_w, ly0 + row * row_h, r, colours[i], leds[i], labels[i], font);
                }
                delete gc;
        }
};

/* ---------------------------------------------------------------- the panel */

class PostCardPanel : public MachinePanel {
    public:
        PostCardPanel(wxWindow *parent, PanelHost *host) : MachinePanel(parent, host, "postcard", "POST card") {
                wxBoxSizer *sizer = new wxBoxSizer(wxVERTICAL);
                card = new PostCardView(this);
                card->SetToolTip("The last code the BIOS wrote to port 80h");
                sizer->Add(card, 0, wxEXPAND | wxALL, FromDIP(6));

                wxFlexGridSizer *grid = new wxFlexGridSizer(2, FromDIP(3), FromDIP(8));
                grid->AddGrowableCol(1);
                grid->Add(Label("BIOS:"), 0, wxALIGN_CENTER_VERTICAL);
                bios_choice = new wxChoice(this, wxID_ANY);
                bios_choice->Append("Auto");
                for (int b = 1; b < POST_BIOS_COUNT; b++)
                        bios_choice->Append(post_card_bios_name(b));
                bios_choice->Append("None");
                bios_choice->SetSelection(0);
                bios_choice->SetToolTip("Which BIOS's table explains the codes (Auto: the one found in the system ROM)");
                bios_choice->Bind(wxEVT_CHOICE, [this](wxCommandEvent &) {
                        last_signature.clear();
                        Refresh();
                });
                grid->Add(bios_choice, 1, wxEXPAND);

                grid->Add(Label("Code:"), 0, wxALIGN_TOP);
                meaning = new wxStaticText(this, wxID_ANY, "-", wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE);
                meaning->SetFont(GetFont().Bold());
                meaning->SetMinSize(wxSize(FromDIP(60), meaning->GetCharHeight() * 2 + FromDIP(2)));
                grid->Add(meaning, 1, wxEXPAND);

                grid->Add(Label("Time:"), 0, wxALIGN_CENTER_VERTICAL);
                timing = new wxStaticText(this, wxID_ANY, "-", wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
                timing->SetMinSize(wxSize(FromDIP(60), -1));
                timing->SetToolTip("How long the POST has been on this code, and the time since the reset (emulated time)");
                grid->Add(timing, 1, wxEXPAND);
                sizer->Add(grid, 0, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(6));

                source = new wxStaticText(this, wxID_ANY, "");
                source->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
                source->SetFont(GetFont().Smaller());
                sizer->Add(source, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(6));

                history = new wxListCtrl(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                         wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_THEME);
                history->AppendColumn("Time", wxLIST_FORMAT_RIGHT, FromDIP(58));
                history->AppendColumn("Code", wxLIST_FORMAT_CENTER, FromDIP(40));
                history->AppendColumn("Meaning", wxLIST_FORMAT_LEFT, FromDIP(240));
                history->SetToolTip("The codes since the last resets, newest last (time since the reset before them). "
                                    "Right click to copy or clear them.");
                history->SetMinSize(wxSize(FromDIP(150), FromDIP(96)));
                history->Bind(wxEVT_SIZE, [this](wxSizeEvent &e) {
                        FitMeaningColumn();
                        e.Skip();
                });
                history->Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent &) { HistoryMenu(); });
                sizer->Add(history, 1, wxEXPAND | wxALL, FromDIP(6));

                SetSizerAndFit(sizer);
                last_writes = 0;
                last_resets = 0;
                rst_until = 0;
                bus_until = 0;
                first = true;
        }

        bool DefaultRight() const override { return true; }
        bool DefaultShown() const override { return false; }

        void UpdateStatus(const MachineStatus &st) override {
                post_card_snapshot(&state);
                wxLongLong now = wxGetLocalTimeMillis();
                bool power = st.state != EMULATION_STOPPED;
                bool running = st.state == EMULATION_RUNNING;

                if (first) {
                        first = false;
                        last_writes = state.writes;
                        last_resets = state.resets;
                }
                if (state.resets != last_resets)
                        rst_until = now + 400;
                if (state.writes != last_writes)
                        bus_until = now + 150;
                bool code_changed = state.writes != last_writes;
                last_resets = state.resets;
                last_writes = state.writes;

                bool leds[LED_COUNT];
                leds[LED_5V] = leds[LED_12V] = leds[LED_M12V] = leds[LED_RAIL4] = power;
                leds[LED_CLK] = running;
                leds[LED_RST] = power && now < rst_until;
                /* the BIOS lights while the POST is still writing codes */
                leds[LED_BIOS] = running && (code_changed || now < bus_until + 600);
                leds[LED_BUS] = running && now < bus_until;
                card->SetState(state.has_code ? state.code : -1, power, leds);

                int bios = Bios();
                if (state.has_code && power) {
                        const char *text = post_card_describe(bios, state.code);
                        SetText(meaning, wxString::Format("%02Xh  ", state.code) +
                                                 (text ? wxString(text) : wxString(bios ? "(not in the table)" : "")));
                        meaning->SetToolTip(meaning->GetLabel());
                        SetText(timing, wxString::Format("%s on this code, %s since reset", Seconds(state.now_us > state.code_us ? state.now_us - state.code_us : 0),
                                                         Seconds(state.now_us)));
                } else {
                        SetText(meaning, power ? "No code since the reset" : "-");
                        SetText(timing, power ? wxString::Format("%s since reset", Seconds(state.now_us)) : wxString("-"));
                }
                if (bios_choice->GetSelection() == 0)
                        SetChoiceAuto(wxString::Format("Auto (%s)", post_card_bios_name(state.bios)));
                SetText(source, bios == POST_BIOS_UNKNOWN
                                        ? wxString("No code table for this BIOS")
                                        : post_card_table_exact(bios) ? wxString("Meanings from this BIOS's source code")
                                                                      : wxString("Usual meanings for this BIOS family: versions differ"));

                UpdateHistory(bios);
        }

    private:
        PostCardView *card;
        wxChoice *bios_choice;
        wxStaticText *meaning, *timing, *source;
        wxListCtrl *history;
        post_card_state_t state;
        uint64_t last_writes;
        uint32_t last_resets;
        wxLongLong rst_until, bus_until;
        wxString last_signature;
        bool first;

        wxStaticText *Label(const wxString &text) {
                wxStaticText *t = new wxStaticText(this, wxID_ANY, text);
                t->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
                return t;
        }

        static void SetText(wxStaticText *t, const wxString &s) {
                if (t->GetLabel() != s)
                        t->SetLabel(s);
        }

        void SetChoiceAuto(const wxString &s) {
                if (bios_choice->GetString(0) != s)
                        bios_choice->SetString(0, s);
        }

        /* The table the codes are read with: the one chosen, or the BIOS found. */
        int Bios() const {
                int sel = bios_choice->GetSelection();
                if (sel <= 0)
                        return state.bios;
                if (sel >= POST_BIOS_COUNT)
                        return POST_BIOS_UNKNOWN;
                return sel;
        }

        static wxString Seconds(uint64_t us) { return wxString::Format("%.3f s", us / 1000000.0); }

        wxString EntryText(const post_card_entry_t &e, int bios) const {
                if (e.reset)
                        return e.repeats ? wxString::Format("Reset (x%u)", e.repeats + 1) : wxString("Reset");
                const char *text = post_card_describe(bios, e.code);
                wxString s = text ? wxString(text) : wxString();
                if (e.repeats)
                        s += wxString::Format(s.empty() ? "(x%u)" : " (x%u)", e.repeats + 1);
                return s;
        }

        void UpdateHistory(int bios) {
                wxString sig = wxString::Format("%d,%d,%u", bios, state.count, state.resets);
                if (state.count) {
                        const post_card_entry_t &a = state.entries[0], &z = state.entries[state.count - 1];
                        sig += wxString::Format(",%d,%llu,%d,%d,%llu,%u", a.code, (unsigned long long)a.time_us, z.code, z.reset,
                                                (unsigned long long)z.time_us, z.repeats > 0 ? 1u : 0u);
                }
                if (sig == last_signature)
                        return;
                last_signature = sig;

                history->Freeze();
                history->DeleteAllItems();
                for (int i = 0; i < state.count; i++) {
                        const post_card_entry_t &e = state.entries[i];
                        long row = history->InsertItem(i, e.reset ? wxString() : Seconds(e.time_us));
                        history->SetItem(row, 1, e.reset ? wxString("--") : wxString::Format("%02X", e.code));
                        history->SetItem(row, 2, EntryText(e, bios));
                        if (e.reset)
                                history->SetItemTextColour(row, wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
                }
                if (state.count)
                        history->EnsureVisible(state.count - 1);
                history->Thaw();
        }

        /* The meaning takes what the time and the code leave. */
        void FitMeaningColumn() {
                int w = history->GetClientSize().x - history->GetColumnWidth(0) - history->GetColumnWidth(1);
                if (w > FromDIP(60) && history->GetColumnWidth(2) != w)
                        history->SetColumnWidth(2, w);
        }

        void HistoryMenu() {
                wxMenu menu;
                menu.Append(1, "&Copy the codes");
                menu.Append(2, "C&lear the codes");
                int id = history->GetPopupMenuSelectionFromUser(menu);
                if (id == 1)
                        CopyHistory();
                else if (id == 2) {
                        post_card_clear();
                        last_signature.clear();
                        host->FocusDisplay();
                }
        }

        void CopyHistory() {
                int bios = Bios();
                wxString text = wxString::Format("POST codes (port 80h), %s\n", post_card_bios_name(bios));
                for (int i = 0; i < state.count; i++) {
                        const post_card_entry_t &e = state.entries[i];
                        if (e.reset)
                                text += "-- " + EntryText(e, bios) + "\n";
                        else
                                text += wxString::Format("%10s  %02X  ", Seconds(e.time_us), e.code) + EntryText(e, bios) + "\n";
                }
                if (wxTheClipboard->Open()) {
                        wxTheClipboard->SetData(new wxTextDataObject(text));
                        wxTheClipboard->Close();
                }
                host->FocusDisplay();
        }
};

MachinePanel *wx_create_post_panel(wxWindow *parent, PanelHost *host) { return new PostCardPanel(parent, host); }
