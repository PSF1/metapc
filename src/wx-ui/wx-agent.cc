/*
  The Agent panel: shown when the machine is driven through MCP (src/mcp/), a small
  pixel-art face, in the style of the status bar portraits of 90s action games, that
  pulls faces at what the agent is doing: it looks at the screen while the agent takes
  a screenshot, sticks its tongue out while it types, follows the mouse, sweats through
  a long wait, gets dizzy on a reset and falls asleep when the agent goes quiet.

  The face is drawn here, pixel by pixel, on a 32x32 grid scaled up without smoothing.
*/
#include "wx-panels.h"

#include <wx/dcbuffer.h>

#include <algorithm>

extern "C" {
#include "mcp.h"
}

/* ---------------------------------------------------------------- the face, as data */

enum Eyes { EYES_OPEN, EYES_WIDE, EYES_HALF, EYES_CLOSED, EYES_HAPPY, EYES_SQUINT, EYES_DIZZY, EYES_PEER };
enum Brows { BROWS_FLAT, BROWS_UP, BROWS_ANGRY, BROWS_WORRIED };
enum Mouth { MOUTH_FLAT, MOUTH_SMILE, MOUTH_GRIN, MOUTH_O, MOUTH_FROWN, MOUTH_GRIT, MOUTH_TONGUE, MOUTH_WAVY, MOUTH_SMIRK };

struct Face {
        Eyes eyes = EYES_OPEN;
        int look_x = 0, look_y = 0; /* -1..1: where the pupils point */
        Brows brows = BROWS_FLAT;
        Mouth mouth = MOUTH_SMILE;
        bool sweat = false, flushed = false, monocle = false, horns = false, zzz = false, stars = false;
        bool blink = true; /* may blink now and then */
        wxString mood;
};

static int sign(int v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); }

/* Chooses the face for what the agent did last. t: a running clock in ms, for the animations. */
static Face face_for(const mcp_activity_t &a, uint32_t t) {
        Face f;
        uint32_t since = a.now_ms - (a.busy ? a.started_ms : a.ended_ms);

        if (a.calls == 0) {
                f.look_x = (int)((t / 1500) % 3) - 1;
                f.mood = "Waiting for the agent";
                return f;
        }
        if (a.busy) {
                switch (a.kind) {
                case MCP_ACT_LOOK:
                        /* The machine's screen is to the left of the panel. */
                        f.eyes = EYES_WIDE, f.look_x = -1, f.brows = BROWS_UP, f.mouth = MOUTH_O, f.blink = false;
                        f.mood = "Looking at the screen";
                        break;
                case MCP_ACT_WAIT:
                        f.look_x = (t / 600) % 2 ? 1 : -1;
                        f.mouth = since > 5000 ? MOUTH_WAVY : MOUTH_FLAT;
                        f.sweat = since > 5000;
                        f.brows = since > 15000 ? BROWS_WORRIED : BROWS_FLAT;
                        f.mood = since > 15000 ? "Still waiting..." : "Waiting for text";
                        break;
                case MCP_ACT_TYPE:
                        f.look_y = 1, f.brows = BROWS_ANGRY, f.mouth = MOUTH_TONGUE;
                        f.mood = "Typing";
                        break;
                case MCP_ACT_MOUSE:
                        f.look_x = sign(a.dx), f.look_y = sign(a.dy), f.mouth = MOUTH_FLAT;
                        f.mood = "Moving the mouse";
                        break;
                case MCP_ACT_CLICK:
                        f.eyes = EYES_SQUINT, f.mouth = MOUTH_O, f.blink = false;
                        f.mood = "Click!";
                        break;
                case MCP_ACT_RUN:
                        f.brows = BROWS_ANGRY, f.mouth = MOUTH_GRIN;
                        f.mood = "Running";
                        break;
                case MCP_ACT_PAUSE:
                        f.eyes = EYES_CLOSED, f.mouth = MOUTH_FLAT, f.blink = false;
                        f.mood = "Hold on";
                        break;
                case MCP_ACT_INSPECT:
                        f.eyes = EYES_PEER, f.monocle = true, f.brows = BROWS_UP, f.mouth = MOUTH_FLAT, f.blink = false;
                        f.mood = "Looking inside";
                        break;
                case MCP_ACT_POKE:
                        f.horns = true, f.brows = BROWS_ANGRY, f.mouth = MOUTH_SMIRK;
                        f.mood = "Poking at the hardware";
                        break;
                case MCP_ACT_MEDIA:
                        f.look_y = 1, f.mouth = MOUTH_O;
                        f.mood = "Changing disks";
                        break;
                case MCP_ACT_RESET:
                        f.eyes = EYES_DIZZY, f.stars = true, f.mouth = MOUTH_WAVY, f.blink = false;
                        f.mood = "Reset!";
                        break;
                case MCP_ACT_STOP:
                        f.eyes = EYES_HAPPY, f.mouth = MOUTH_SMILE, f.blink = false;
                        f.mood = "Bye!";
                        break;
                default:
                        f.look_x = -1;
                        f.mood = "Checking";
                        break;
                }
                return f;
        }

        /* Done. */
        if (!a.ok && since < 4000) {
                if (a.recent_errors >= 3) {
                        f.brows = BROWS_ANGRY, f.mouth = MOUTH_GRIT, f.flushed = true;
                        f.mood = "Grrr";
                } else {
                        f.brows = BROWS_WORRIED, f.mouth = MOUTH_FROWN, f.sweat = true;
                        f.mood = "Oops";
                }
                return f;
        }
        if (a.kind == MCP_ACT_STOP) {
                f.eyes = EYES_HAPPY, f.blink = false;
                f.mood = "Done";
                return f;
        }
        if (a.kind == MCP_ACT_RESET && since < 2500) {
                f.eyes = EYES_DIZZY, f.stars = true, f.mouth = MOUTH_WAVY, f.blink = false;
                f.mood = "Rebooting";
                return f;
        }
        if (since < 1500) {
                f.mouth = a.found ? MOUTH_GRIN : MOUTH_SMILE;
                f.brows = a.found ? BROWS_UP : BROWS_FLAT;
                f.mood = a.found ? "Found it!" : "OK";
                return f;
        }
        if (since > 60000) {
                f.eyes = EYES_CLOSED, f.mouth = (t / 1200) % 2 ? MOUTH_O : MOUTH_FLAT, f.zzz = true, f.blink = false;
                f.mood = "Zzz";
                return f;
        }
        if (since > 20000) {
                f.eyes = EYES_HALF, f.mouth = MOUTH_FLAT;
                f.look_x = (t / 2500) % 4 == 1 ? 1 : 0;
                f.mood = "Idle";
                return f;
        }
        /* Thinking about the next step: an occasional glance at the screen. */
        f.look_x = (t / 1800) % 3 == 0 ? -1 : 0;
        f.mood = "Thinking";
        return f;
}

/* ---------------------------------------------------------------- the face, as pixels */

#define GRID 32

static const uint32_t C_BG = 0x24242c, C_BG2 = 0x2e2e38, C_OUT = 0x2a1a10, C_SKIN = 0xe0a878, C_SHADE = 0xb87c50,
                      C_LIGHT = 0xf0c498, C_HAIR = 0x5a3418, C_HAIR2 = 0x7a4a24, C_WHITE = 0xf4f4f0, C_PUPIL = 0x2860a0,
                      C_DARK = 0x301810, C_MOUTH = 0x601818, C_TONGUE = 0xe05060, C_SET = 0x3c3c44, C_SET2 = 0x6c6c78,
                      C_LED = 0x40e060, C_SWEAT = 0x80c8ff, C_RED = 0xe04040, C_GOLD = 0xf0c040, C_HORN = 0xc02020;

class Canvas {
    public:
        uint32_t px[GRID][GRID];
        void Set(int x, int y, uint32_t c) {
                if (x >= 0 && x < GRID && y >= 0 && y < GRID)
                        px[y][x] = c;
        }
        void Rect(int x0, int y0, int x1, int y1, uint32_t c) {
                for (int y = y0; y <= y1; y++)
                        for (int x = x0; x <= x1; x++)
                                Set(x, y, c);
        }
        void HLine(int x0, int x1, int y, uint32_t c) { Rect(x0, y, x1, y, c); }
};

/* Left and right edge of the head on each row, from row 5 to row 28. */
static const struct {
        int y, x0, x1;
} head_rows[] = {{5, 11, 20},  {6, 10, 21},  {7, 9, 22},   {8, 9, 22},   {9, 8, 23},   {10, 8, 23},  {11, 8, 23},
                 {12, 8, 23},  {13, 8, 23},  {14, 8, 23},  {15, 8, 23},  {16, 8, 23},  {17, 8, 23},  {18, 8, 23},
                 {19, 8, 23},  {20, 9, 22},  {21, 9, 22},  {22, 9, 22},  {23, 10, 21}, {24, 10, 21}, {25, 11, 20},
                 {26, 12, 19}, {27, 13, 18}};

static void draw_eye(Canvas &c, int x0, const Face &f, bool left, uint32_t t) {
        const int y0 = 13;
        switch (f.eyes) {
        case EYES_CLOSED:
                c.HLine(x0, x0 + 2, y0 + 1, C_DARK);
                return;
        case EYES_HAPPY: /* ^ ^ */
                c.Set(x0, y0 + 1, C_DARK);
                c.Set(x0 + 1, y0, C_DARK);
                c.Set(x0 + 2, y0 + 1, C_DARK);
                return;
        case EYES_SQUINT:
                c.HLine(x0, x0 + 2, y0 + 1, C_DARK);
                c.Set(x0 + (left ? 2 : 0), y0, C_DARK);
                return;
        case EYES_DIZZY: {
                /* The pupil goes round the eye. */
                static const int ring[8][2] = {{0, 0}, {1, 0}, {2, 0}, {2, 1}, {2, 2}, {1, 2}, {0, 2}, {0, 1}};
                c.Rect(x0, y0 - 1, x0 + 2, y0 + 1, C_WHITE);
                int i = (int)((t / 90 + (left ? 0 : 4)) % 8);
                c.Set(x0 + ring[i][0], y0 - 1 + ring[i][1], C_DARK);
                return;
        }
        case EYES_WIDE:
                c.Rect(x0, y0 - 1, x0 + 2, y0 + 1, C_WHITE);
                c.Rect(x0 + 1 + f.look_x, y0 - 1 + (f.look_y + 1) / 2, x0 + 1 + f.look_x, y0 + (f.look_y + 1) / 2, C_PUPIL);
                return;
        case EYES_HALF:
                c.HLine(x0, x0 + 2, y0, C_SHADE);
                c.HLine(x0, x0 + 2, y0 + 1, C_WHITE);
                c.Set(x0 + 1 + f.look_x, y0 + 1, C_PUPIL);
                return;
        case EYES_PEER: /* the left one squints, the right one (behind the monocle) opens wide */
                if (left) {
                        c.HLine(x0, x0 + 2, y0 + 1, C_DARK);
                        return;
                }
                c.Rect(x0, y0 - 1, x0 + 2, y0 + 1, C_WHITE);
                c.Rect(x0 + 1, y0 - 1, x0 + 1, y0 + 1, C_PUPIL);
                return;
        case EYES_OPEN:
        default:
                c.Rect(x0, y0, x0 + 2, y0 + 1, C_WHITE);
                if (f.look_y < 0)
                        c.Set(x0 + 1 + f.look_x, y0, C_PUPIL);
                else if (f.look_y > 0)
                        c.Set(x0 + 1 + f.look_x, y0 + 1, C_PUPIL);
                else
                        c.Rect(x0 + 1 + f.look_x, y0, x0 + 1 + f.look_x, y0 + 1, C_PUPIL);
                return;
        }
}

static void draw_brows(Canvas &c, Brows b) {
        switch (b) {
        case BROWS_UP:
                c.HLine(10, 13, 10, C_HAIR);
                c.HLine(18, 21, 10, C_HAIR);
                break;
        case BROWS_ANGRY: /* down towards the nose */
                c.HLine(10, 11, 10, C_HAIR), c.HLine(12, 13, 11, C_HAIR);
                c.HLine(18, 19, 11, C_HAIR), c.HLine(20, 21, 10, C_HAIR);
                break;
        case BROWS_WORRIED: /* up towards the nose */
                c.HLine(10, 11, 11, C_HAIR), c.HLine(12, 13, 10, C_HAIR);
                c.HLine(18, 19, 10, C_HAIR), c.HLine(20, 21, 11, C_HAIR);
                break;
        default:
                c.HLine(10, 13, 11, C_HAIR);
                c.HLine(18, 21, 11, C_HAIR);
                break;
        }
}

static void draw_mouth(Canvas &c, Mouth m, uint32_t t) {
        switch (m) {
        case MOUTH_FLAT:
                c.HLine(14, 17, 22, C_DARK);
                break;
        case MOUTH_SMILE:
                c.HLine(14, 17, 23, C_DARK);
                c.Set(13, 22, C_DARK), c.Set(18, 22, C_DARK);
                break;
        case MOUTH_GRIN:
                c.Rect(13, 22, 18, 23, C_MOUTH);
                c.HLine(14, 17, 22, C_WHITE);
                c.Set(12, 21, C_DARK), c.Set(19, 21, C_DARK);
                c.HLine(14, 17, 24, C_SHADE);
                break;
        case MOUTH_SMIRK: /* one side up */
                c.HLine(13, 16, 23, C_DARK);
                c.Set(17, 22, C_DARK), c.Set(18, 21, C_DARK);
                c.Set(16, 22, C_WHITE);
                break;
        case MOUTH_O:
                c.Rect(15, 21, 16, 23, C_MOUTH);
                c.Set(14, 22, C_DARK), c.Set(17, 22, C_DARK);
                c.HLine(15, 16, 20, C_DARK), c.HLine(15, 16, 24, C_DARK);
                break;
        case MOUTH_FROWN:
                c.HLine(14, 17, 22, C_DARK);
                c.Set(13, 23, C_DARK), c.Set(18, 23, C_DARK);
                break;
        case MOUTH_GRIT:
                c.Rect(12, 21, 19, 23, C_DARK);
                c.HLine(13, 18, 22, C_WHITE);
                c.Set(14, 22, C_DARK), c.Set(16, 22, C_DARK), c.Set(18, 22, C_DARK);
                break;
        case MOUTH_TONGUE:
                c.HLine(14, 17, 22, C_DARK);
                c.Rect(16, 23, 17, 23, C_TONGUE);
                if ((t / 300) % 2)
                        c.Set(17, 24, C_TONGUE);
                break;
        case MOUTH_WAVY:
                for (int x = 13; x <= 18; x++)
                        c.Set(x, 22 + ((x + t / 250) % 2), C_DARK);
                break;
        }
}

static void draw_face(Canvas &c, const Face &f, uint32_t t) {
        /* Background: a dark panel with a faint grid. */
        for (int y = 0; y < GRID; y++)
                for (int x = 0; x < GRID; x++)
                        c.px[y][x] = ((x + y) % 2) ? C_BG : C_BG2;

        /* Head: the outline, then the skin with a shadow on its right. */
        for (const auto &r : head_rows)
                c.HLine(r.x0 - 1, r.x1 + 1, r.y, C_OUT);
        c.HLine(12, 19, 4, C_OUT);
        c.HLine(14, 17, 28, C_OUT);
        for (const auto &r : head_rows) {
                c.HLine(r.x0, r.x1, r.y, C_SKIN);
                c.HLine(r.x1 - 1, r.x1, r.y, C_SHADE);
                c.Set(r.x0, r.y, C_LIGHT);
        }
        /* Ears. */
        c.Rect(6, 14, 7, 18, C_SKIN), c.Set(6, 14, C_OUT), c.Set(6, 18, C_OUT);
        c.Rect(24, 14, 25, 18, C_SHADE), c.Set(25, 14, C_OUT), c.Set(25, 18, C_OUT);

        /* Hair: a messy top and short sideburns. */
        c.HLine(11, 20, 4, C_HAIR);
        c.HLine(9, 22, 5, C_HAIR);
        c.HLine(8, 23, 6, C_HAIR);
        c.HLine(8, 23, 7, C_HAIR);
        c.HLine(8, 23, 8, C_HAIR);
        for (int x = 8; x <= 23; x++)
                if (x % 3 != 1)
                        c.Set(x, 9, C_HAIR);
        c.Rect(8, 9, 8, 12, C_HAIR), c.Rect(23, 9, 23, 12, C_HAIR);
        c.Set(13, 3, C_HAIR), c.Set(16, 2, C_HAIR), c.Set(16, 3, C_HAIR), c.Set(19, 3, C_HAIR);
        c.HLine(10, 15, 6, C_HAIR2), c.HLine(12, 13, 5, C_HAIR2);

        if (f.horns) {
                c.Rect(9, 2, 10, 4, C_HORN), c.Set(9, 1, C_HORN);
                c.Rect(21, 2, 22, 4, C_HORN), c.Set(22, 1, C_HORN);
        }

        /* The headset of an operator: band over the hair, ear cups, microphone. */
        c.HLine(9, 22, 3, C_SET);
        c.Set(8, 4, C_SET), c.Set(23, 4, C_SET);
        c.Rect(7, 5, 7, 12, C_SET), c.Rect(24, 5, 24, 12, C_SET);
        c.Rect(4, 12, 7, 19, C_SET), c.Rect(24, 12, 27, 19, C_SET);
        c.Rect(5, 13, 5, 18, C_SET2), c.Rect(26, 13, 26, 18, C_SET2);
        c.Set(5, 19, C_SET), c.Set(6, 20, C_SET), c.Set(7, 21, C_SET), c.Set(8, 22, C_SET), c.Set(9, 23, C_SET);
        c.Rect(10, 23, 11, 24, C_SET2);
        /* Its light is on while the agent is talking to the machine. */
        c.Set(27, 13, (t / 400) % 2 ? C_LED : C_SET);

        /* Nose. */
        c.Rect(15, 16, 16, 18, C_SKIN);
        c.Set(16, 17, C_SHADE), c.HLine(15, 17, 19, C_SHADE);

        if (f.flushed) {
                c.HLine(10, 12, 19, C_RED), c.HLine(19, 21, 19, C_RED);
        }

        bool blink = f.blink && (t % 3700) < 140;
        Face eyes = f;
        if (blink)
                eyes.eyes = EYES_CLOSED;
        draw_eye(c, 11, eyes, true, t);
        draw_eye(c, 18, eyes, false, t);
        draw_brows(c, f.brows);
        draw_mouth(c, f.mouth, t);

        if (f.monocle) {
                c.HLine(18, 20, 11, C_GOLD), c.HLine(18, 20, 15, C_GOLD);
                c.Rect(17, 12, 17, 14, C_GOLD), c.Rect(21, 12, 21, 14, C_GOLD);
                c.Set(21, 16, C_GOLD), c.Set(22, 17, C_GOLD), c.Set(22, 18, C_GOLD);
        }
        if (f.sweat) {
                int y = 9 + (int)((t / 200) % 4);
                c.Set(22, y, C_SWEAT), c.Set(22, y + 1, C_SWEAT), c.Set(21, y + 1, C_SWEAT);
        }
        if (f.zzz) {
                /* Two Zs drifting up on the right. */
                int up = (int)((t / 500) % 2);
                int zy[2] = {9 - up, 3 - up};
                int zx[2] = {26, 29};
                for (int i = 0; i < 2; i++) {
                        c.HLine(zx[i] - 1, zx[i] + 1, zy[i], C_WHITE);
                        c.Set(zx[i], zy[i] + 1, C_WHITE);
                        c.HLine(zx[i] - 1, zx[i] + 1, zy[i] + 2, C_WHITE);
                }
        }
        if (f.stars) {
                /* Stars going round the head. */
                for (int i = 0; i < 3; i++) {
                        int phase = (int)((t / 120 + i * 6) % 18);
                        int x = phase < 9 ? 6 + phase * 2 : 6 + (17 - phase) * 2;
                        int y = phase < 9 ? 1 : 2;
                        c.Set(x, y, C_GOLD), c.Set(x - 1, y + 1, C_GOLD), c.Set(x + 1, y + 1, C_GOLD), c.Set(x, y + 2, C_GOLD);
                }
        }
}

/* ---------------------------------------------------------------- the panel */

class FaceView : public wxWindow {
    public:
        FaceView(wxWindow *parent) : wxWindow(parent, wxID_ANY) {
                SetBackgroundStyle(wxBG_STYLE_PAINT);
                Bind(wxEVT_PAINT, &FaceView::OnPaint, this);
        }
        void SetFace(const Face &f, uint32_t t) {
                face = f;
                time = t;
                Refresh(false);
        }

    private:
        Face face;
        uint32_t time = 0;

        void OnPaint(wxPaintEvent &) {
                wxAutoBufferedPaintDC dc(this);
                wxSize size = GetClientSize();
                dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
                dc.Clear();

                Canvas c;
                draw_face(c, face, time);
                wxImage image(GRID, GRID);
                unsigned char *rgb = image.GetData();
                for (int y = 0; y < GRID; y++)
                        for (int x = 0; x < GRID; x++) {
                                uint32_t p = c.px[y][x];
                                *rgb++ = (p >> 16) & 0xff;
                                *rgb++ = (p >> 8) & 0xff;
                                *rgb++ = p & 0xff;
                        }
                int scale = std::max(1, (std::min(size.x, size.y) - 6) / GRID);
                image.Rescale(GRID * scale, GRID * scale, wxIMAGE_QUALITY_NEAREST);
                int x = (size.x - GRID * scale) / 2, y = (size.y - GRID * scale) / 2;
                dc.DrawBitmap(wxBitmap(image), x, y);

                /* A bevelled frame, as on an old status bar. */
                int w = GRID * scale;
                dc.SetBrush(*wxTRANSPARENT_BRUSH);
                dc.SetPen(wxPen(wxColour(0x60, 0x60, 0x70), 2));
                dc.DrawLine(x - 2, y - 2, x + w + 1, y - 2);
                dc.DrawLine(x - 2, y - 2, x - 2, y + w + 1);
                dc.SetPen(wxPen(wxColour(0x08, 0x08, 0x0c), 2));
                dc.DrawLine(x + w + 1, y - 2, x + w + 1, y + w + 1);
                dc.DrawLine(x - 2, y + w + 1, x + w + 1, y + w + 1);
        }
};

class AgentPanel : public MachinePanel {
    public:
        AgentPanel(wxWindow *parent, PanelHost *host) : MachinePanel(parent, host, "agent", "Agent") {
                /* The face on the left, as on a status bar; what it is doing on the right. */
                wxBoxSizer *sizer = new wxBoxSizer(wxHORIZONTAL);
                view = new FaceView(this);
                view->SetMinSize(FromDIP(wxSize(GRID * 3 + 8, GRID * 3 + 8)));
                sizer->Add(view, 0, wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(6));
                wxBoxSizer *text = new wxBoxSizer(wxVERTICAL);
                mood = new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE);
                mood->SetFont(mood->GetFont().Bold().Scaled(1.2f));
                text->Add(mood, 0, wxEXPAND | wxBOTTOM, FromDIP(4));
                doing = new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize,
                                         wxST_NO_AUTORESIZE | wxST_ELLIPSIZE_END);
                text->Add(doing, 0, wxEXPAND | wxBOTTOM, FromDIP(4));
                calls = new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE);
                calls->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
                text->Add(calls, 0, wxEXPAND);
                sizer->Add(text, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
                SetSizerAndFit(sizer);
                SetMinSize(wxSize(FromDIP(150), GetBestSize().y));
                Tick();
        }

        bool DefaultRight() const override { return true; }

        void UpdateStatus(const MachineStatus &) override { Tick(); }

    private:
        FaceView *view;
        wxStaticText *mood, *doing, *calls;
        wxString last_tip;

        void Tick() {
                mcp_activity_t a;
                mcp_get_activity(&a);
                Face f = face_for(a, a.now_ms);
                view->SetFace(f, a.now_ms);
                SetText(mood, f.mood);
                SetText(doing, a.calls ? wxString::FromUTF8(a.text) : wxString("MCP connection ready"));
                SetText(calls, a.calls == 1 ? wxString("1 tool call") : wxString::Format("%d tool calls", a.calls));
                if (a.calls)
                        doing->SetToolTip(wxString::Format("%s\n%d tool calls so far", wxString::FromUTF8(a.text), a.calls));
        }

        static void SetText(wxStaticText *t, const wxString &s) {
                if (t->GetLabel() != s)
                        t->SetLabel(s);
        }
};

MachinePanel *wx_create_agent_panel(wxWindow *parent, PanelHost *host) {
        if (!mcp_active())
                return NULL;
        return new AgentPanel(parent, host);
}
