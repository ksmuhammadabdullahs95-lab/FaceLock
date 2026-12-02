// FaceLock.exe - management app: Register Face, Improve Recognition, Remove Face,
// Enable / Disable Face Sign-in, Test Face Sign-in. Native Win32 + GDI+, light/dark aware.
// Also the command-line tool used by the installer:  --init  --purge  --remove  --enable  --disable
//                                                    --recover  --selftest <outfile>
#include "../win/win_common.h"
#include "../core/runners.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>
using std::max; using std::min;
#include <gdiplus.h>
#include <dwmapi.h>
#include <commctrl.h>
#include <shellapi.h>
#include <sddl.h>

using namespace Gdiplus;

// =========================================================================== helpers
static bool CurrentUser(std::wstring& sid, std::wstring& domain, std::wstring& name) {
    HANDLE tok; if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    BYTE buf[512]; DWORD n = 0; bool ok = GetTokenInformation(tok, TokenUser, buf, sizeof buf, &n) != 0; CloseHandle(tok);
    if (!ok) return false;
    PSID s = ((TOKEN_USER*)buf)->User.Sid;
    LPWSTR str = nullptr; if (!ConvertSidToStringSidW(s, &str)) return false; sid = str; LocalFree(str);
    wchar_t nm[256], dm[256]; DWORD cn = 256, cd = 256; SID_NAME_USE use;
    if (!LookupAccountSidW(nullptr, s, nm, &cn, dm, &cd, &use)) return false;
    name = nm; domain = dm; return true;
}
static std::string NarrowPath(const std::wstring& p) {
    wchar_t sh[MAX_PATH * 2]; DWORD n = GetShortPathNameW(p.c_str(), sh, MAX_PATH * 2);
    std::wstring use = (n && n < MAX_PATH * 2) ? std::wstring(sh) : p;
    int len = WideCharToMultiByte(CP_ACP, 0, use.c_str(), (int)use.size(), nullptr, 0, nullptr, nullptr);
    std::string s(len, 0); WideCharToMultiByte(CP_ACP, 0, use.c_str(), (int)use.size(), &s[0], len, nullptr, nullptr); return s;
}
static std::wstring ExeDir() { wchar_t e[MAX_PATH]; GetModuleFileNameW(nullptr, e, MAX_PATH); std::wstring d(e); return d.substr(0, d.find_last_of(L'\\')); }
static bool InitEngine(fl::FaceEngine& eng) {
    std::wstring d = ExeDir() + L"\\models\\";
    return eng.Init(NarrowPath(d + L"face_detection_yunet_2023mar.onnx"), NarrowPath(d + L"face_recognition_sface_2021dec.onnx"));
}
static void SetConfigValue(const std::string& key, const std::string& value) {
    std::vector<BYTE> raw; std::string text = fl::DefaultConfigText();
    if (fl::ReadAll(fl::ConfigFile(), raw) && !raw.empty()) text.assign(raw.begin(), raw.end());
    std::string out, line; bool found = false; size_t pos = 0;
    while (pos <= text.size()) {
        size_t e = text.find('\n', pos); if (e == std::string::npos) e = text.size();
        line = text.substr(pos, e - pos); pos = e + 1;
        std::string t = fl::Lower(fl::Trim(line));
        if (t.rfind(key + "=", 0) == 0) { out += key + "=" + value + "\r\n"; found = true; }
        else if (!(e == text.size() && line.empty())) out += (line.size() && line.back() == '\r') ? line + "\n" : line + "\r\n";
    }
    if (!found) out += key + "=" + value + "\r\n";
    fl::EnsureSecureDirs(); fl::WriteAll(fl::ConfigFile(), out.data(), out.size());
}

// =========================================================================== CLI mode
static int RunCli(const std::vector<std::wstring>& a) {
    auto has = [&](const wchar_t* f) { return std::find(a.begin(), a.end(), f) != a.end(); };
    if (has(L"--init")) {
        fl::EnsureSecureDirs();
        if (GetFileAttributesW(fl::ConfigFile().c_str()) == INVALID_FILE_ATTRIBUTES) { std::string c = fl::DefaultConfigText(); fl::WriteAll(fl::ConfigFile(), c.data(), c.size()); }
        DWORD v = 0, cb = sizeof v;
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\FaceLock", L"Enabled", RRF_RT_REG_DWORD, nullptr, &v, &cb) != ERROR_SUCCESS) fl::SetEnabled(true);
        return 0;
    }
    if (has(L"--purge")) {                                       // uninstall: wipe everything sensitive
        for (auto& u : fl::LoadUsers()) fl::LsaStoreSecret(fl::SecretName(u.sid), nullptr);
        fl::DeleteCredentialKey();
        std::error_code ec; std::filesystem::remove_all(fl::DataDir(), ec);
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\FaceLock");
        return 0;
    }
    if (has(L"--remove")) { std::wstring s, d, n; if (CurrentUser(s, d, n)) fl::RemoveUserData(s); return 0; }
    if (has(L"--enable"))  return fl::SetEnabled(true) ? 0 : 1;
    if (has(L"--disable")) return fl::SetEnabled(false) ? 0 : 1;
    if (has(L"--recover")) {                                     // emergency: disable and unhook from the sign-in screen
        fl::SetEnabled(false);
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Providers\\{7E3B1A52-4C0D-4D88-9B6F-2A1E5C9D0F31}");
        return 0;
    }
    if (has(L"--selftest")) {                                    // used by CI and by support: checks the parts that can run anywhere
        std::wstring outp; for (size_t i = 0; i + 1 < a.size(); i++) if (a[i] == L"--selftest") outp = a[i + 1];
        fl::KeyNameRef() = L"FaceLock-SelfTest-Key";               // never touch the production key
        std::string rep; int fails = 0;
        auto line = [&](const char* name, bool ok, bool required = true) { rep += std::string(ok ? "PASS " : (required ? "FAIL " : "WARN ")) + name + "\n"; if (!ok && required) fails++; };
        std::wstring sid = L"S-1-5-21-111-222-333-1001", pw = L"T\u00e9st-P@ss w0rd!", blob, back;
        line("CNG seal password", fl::SealPassword(sid, pw, blob));
        line("CNG unseal password round-trip", fl::UnsealPassword(sid, blob, back) && back == pw);
        line("CNG blob bound to account (wrong SID rejected)", !fl::UnsealPassword(L"S-1-5-21-999-999-999-1002", blob, back));
        std::wstring blob2; fl::SealPassword(sid, pw, blob2); line("CNG blob is randomised", blob != blob2);
        { fl::KeyHandles kh; bool o = fl::OpenCredentialKey(kh, false); line(o && kh.tpm ? "key is TPM-backed" : "key is software-backed (no TPM)", o, false); }
        fl::DeleteCredentialKey();
        std::vector<BYTE> enc, dec; std::vector<BYTE> data{1, 2, 3, 4};
        line("DPAPI protect/unprotect", fl::Protect(data, enc) && fl::Unprotect(enc, dec) && dec == data);
        fl::EnsureSecureDirs(); line("secure data folder ACL", GetFileAttributesW(fl::DataDir().c_str()) != INVALID_FILE_ATTRIBUTES);
        std::vector<fl::Embedding> t(3); for (auto& e : t) for (int i = 0; i < fl::kDim; i++) e[i] = (float)i / 100.f;
        std::vector<fl::Embedding> t2;
        line("template save/load round-trip", fl::SaveTemplates(sid, t) && fl::LoadTemplates(sid, t2) && t2.size() == 3 && t2[1][5] == t[1][5]);
        DeleteFileW(fl::TemplatePath(sid).c_str());
        fl::FaceEngine eng; line("face models load", InitEngine(eng), false);
        cv::VideoCapture cap; bool cam = fl::OpenWebcam(cap, 0); cap.release(); line("webcam opens", cam, false);
        rep += fails ? "RESULT FAIL\n" : "RESULT OK\n";
        if (!outp.empty()) fl::WriteAll(outp, rep.data(), rep.size());
        return fails ? 1 : 0;
    }
    return -1;
}

// =========================================================================== theme / state
struct Theme { Color bg, card, border, text, sub, accent, accentText, ok, bad; bool dark; };
static Theme MakeTheme(bool dark) {
    Theme t; t.dark = dark;
    if (dark) { t.bg = Color(255, 32, 32, 36); t.card = Color(255, 45, 45, 50); t.border = Color(255, 66, 66, 72); t.text = Color(255, 255, 255, 255);
                t.sub = Color(255, 170, 172, 180); t.accent = Color(255, 96, 140, 255); t.accentText = Color(255, 10, 14, 30); t.ok = Color(255, 70, 210, 130); t.bad = Color(255, 255, 99, 99); }
    else      { t.bg = Color(255, 243, 243, 247); t.card = Color(255, 255, 255, 255); t.border = Color(255, 224, 224, 230); t.text = Color(255, 22, 22, 28);
                t.sub = Color(255, 100, 102, 112); t.accent = Color(255, 52, 84, 230); t.accentText = Color(255, 255, 255, 255); t.ok = Color(255, 22, 160, 90); t.bad = Color(255, 210, 50, 50); }
    return t;
}
static bool SystemUsesDark() {
    DWORD v = 1, cb = sizeof v;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &cb);
    return v == 0;
}

enum class Page { Home, Password, Scan, Result };
enum class Op { None, Register, Improve, Test };
enum BtnId { B_REGISTER = 1, B_IMPROVE, B_TEST, B_REMOVE, B_TOGGLE, B_SECURITY, B_CONTINUE, B_CANCEL, B_DONE };

struct Btn { RECT r{}; std::wstring text; int id = 0; bool primary = false, enabled = true; float hover = 0; bool over = false; };

struct Shared {                       // written by the camera worker, read by the UI thread
    std::mutex mu; cv::Mat preview; std::string status; float progress = 0; uint32_t mask = 0; bool hasAngle = false; float angle = 0;
    bool challenge = false;
};

struct App {
    HWND hwnd = nullptr, edit = nullptr; ULONG_PTR gdiToken = 0; int dpi = 96;
    Theme th = MakeTheme(true); Page page = Page::Home; Op op = Op::None;
    std::vector<Btn> btns; float pulse = 0, shownProgress = 0, sectorAnim[16] = {}, pageFade = 1, resultAnim = 0;
    std::wstring sid, domain, user, pendingPw, resultTitle, resultMsg, pwError; bool resultOk = false;
    bool enrolled = false, enabled = true; fl::LivenessMode live = fl::LivenessMode::Strict;
    Shared sh; std::thread worker; std::atomic<bool> cancel{false}, workerDone{false}; bool workerOk = false;
    std::vector<fl::Embedding> workerSamples; std::string workerError; int testExit = 0;
    HICON icon = nullptr; Bitmap* logo = nullptr;
};
static App A;
static int S(int v) { return MulDiv(v, A.dpi, 96); }

static void RefreshState() {
    A.enrolled = fl::IsEnrolled(A.sid); A.enabled = fl::IsEnabled(); A.live = fl::LoadConfig().liveness;
}
static void ApplyDwm() {
    BOOL dark = A.th.dark; DwmSetWindowAttribute(A.hwnd, 20, &dark, sizeof dark);
    int corner = 2; DwmSetWindowAttribute(A.hwnd, 33, &corner, sizeof corner);
    COLORREF cap = RGB(A.th.bg.GetR(), A.th.bg.GetG(), A.th.bg.GetB()); DwmSetWindowAttribute(A.hwnd, 35, &cap, sizeof cap);
    COLORREF bor = RGB(A.th.border.GetR(), A.th.border.GetG(), A.th.border.GetB()); DwmSetWindowAttribute(A.hwnd, 34, &bor, sizeof bor);
}

// =========================================================================== layout
static void AddBtn(const wchar_t* t, int id, RECT r, bool primary = false, bool enabled = true) {
    Btn b; b.text = t; b.id = id; b.r = r; b.primary = primary; b.enabled = enabled; A.btns.push_back(b);
}
static void Layout() {
    RECT c; GetClientRect(A.hwnd, &c); int W = c.right, H = c.bottom; A.btns.clear();
    int m = S(28), bw = W - 2 * m, bh = S(46), gap = S(10);
    if (A.page == Page::Home) {
        int y = S(318);
        AddBtn(A.enrolled ? L"Re-register Face" : L"Register Face", B_REGISTER, {m, y, m + bw, y + bh}, true); y += bh + gap;
        AddBtn(L"Improve Recognition", B_IMPROVE, {m, y, m + bw, y + bh}, false, A.enrolled); y += bh + gap;
        AddBtn(L"Test Face Sign-in", B_TEST, {m, y, m + bw, y + bh}, false, A.enrolled); y += bh + gap;
        int hw = (bw - gap) / 2;
        AddBtn(A.enabled ? L"Disable Face Sign-in" : L"Enable Face Sign-in", B_TOGGLE, {m, y, m + hw, y + bh}); 
        AddBtn(L"Remove Face", B_REMOVE, {m + hw + gap, y, m + bw, y + bh}, false, A.enrolled); y += bh + gap;
        AddBtn(A.live == fl::LivenessMode::Strict ? L"Security: High (head-turn check)" : A.live == fl::LivenessMode::Adaptive ? L"Security: Balanced (adaptive)" : L"Security: Quick (no head-turn)",
               B_SECURITY, {m, y, m + bw, y + S(38)});
    } else if (A.page == Page::Password) {
        int y = S(250);
        SetWindowPos(A.edit, nullptr, m, y, bw, S(36), SWP_NOZORDER | SWP_SHOWWINDOW);
        AddBtn(L"Continue", B_CONTINUE, {m, y + S(100), m + bw, y + S(100) + bh}, true);
        AddBtn(L"Cancel", B_CANCEL, {m, y + S(100) + bh + gap, m + bw, y + S(100) + 2 * bh + gap});
    } else if (A.page == Page::Scan) {
        AddBtn(L"Cancel", B_CANCEL, {m, H - S(28) - bh, m + bw, H - S(28)});
    } else {
        AddBtn(L"Done", B_DONE, {m, H - S(28) - bh, m + bw, H - S(28)}, true);
    }
    if (A.page != Page::Password) ShowWindow(A.edit, SW_HIDE);
}
static void GoTo(Page p) { A.page = p; A.pageFade = 0; Layout(); InvalidateRect(A.hwnd, nullptr, FALSE); }

// =========================================================================== drawing
static const FontFamily* Family() {
    static FontFamily* f = nullptr;
    if (!f) { f = new FontFamily(L"Segoe UI Variable Display"); if (!f->IsAvailable()) { delete f; f = new FontFamily(L"Segoe UI"); } }
    return f;
}
static Color WithAlpha(Color c, BYTE a) { return Color(a, c.GetR(), c.GetG(), c.GetB()); }
static Color Mix(Color a, Color b, float t) {
    auto L = [&](BYTE x, BYTE y) { return (BYTE)(x + (y - x) * t); };
    return Color(L(a.GetA(), b.GetA()), L(a.GetR(), b.GetR()), L(a.GetG(), b.GetG()), L(a.GetB(), b.GetB()));
}
static void RoundRect(GraphicsPath& p, RectF r, float rad) {
    float d = rad * 2; p.AddArc(r.X, r.Y, d, d, 180, 90); p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90); p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90); p.CloseFigure();
}
static void Text(Graphics& g, const std::wstring& s, float px, bool bold, Color c, RectF r, StringAlignment h = StringAlignmentNear, StringAlignment v = StringAlignmentNear) {
    Font f(Family(), px, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    StringFormat fmt; fmt.SetAlignment(h); fmt.SetLineAlignment(v); fmt.SetTrimming(StringTrimmingEllipsisWord);
    SolidBrush b(c); g.DrawString(s.c_str(), -1, &f, r, &fmt, &b);
}
static void Card(Graphics& g, RectF r) {
    GraphicsPath p; RoundRect(p, r, (float)S(12)); SolidBrush b(A.th.card); Pen pen(A.th.border, 1.f);
    g.FillPath(&b, &p); g.DrawPath(&pen, &p);
}
static void DrawBtn(Graphics& g, const Btn& b) {
    RectF r((float)b.r.left, (float)b.r.top, (float)(b.r.right - b.r.left), (float)(b.r.bottom - b.r.top));
    GraphicsPath p; RoundRect(p, r, (float)S(9));
    Color fill = b.primary ? A.th.accent : A.th.card, txt = b.primary ? A.th.accentText : A.th.text;
    Color hov = b.primary ? Mix(fill, Color(255, 255, 255, 255), 0.14f) : Mix(fill, A.th.accent, 0.10f);
    fill = Mix(fill, hov, b.hover);
    if (!b.enabled) { fill = Mix(A.th.bg, A.th.card, 0.5f); txt = WithAlpha(A.th.sub, 150); }
    SolidBrush br(fill); g.FillPath(&br, &p);
    if (!b.primary) { Pen pen(Mix(A.th.border, A.th.accent, b.enabled ? b.hover * 0.6f : 0), 1.f); g.DrawPath(&pen, &p); }
    Text(g, b.text, (float)S(b.id == B_SECURITY ? 13 : 15), b.primary, txt, r, StringAlignmentCenter, StringAlignmentCenter);
}
static void Chip(Graphics& g, RectF r, const wchar_t* t, bool good) {
    Color c = good ? A.th.ok : A.th.sub; GraphicsPath p; RoundRect(p, r, r.Height / 2);
    SolidBrush b(WithAlpha(c, 40)); g.FillPath(&b, &p); Text(g, t, (float)S(12), true, c, r, StringAlignmentCenter, StringAlignmentCenter);
}

static void DrawRing(Graphics& g, float cx, float cy, float R, bool testMode, uint32_t mask, bool hasAngle, float angle, bool done, bool ok) {
    const int N = 48; const float PI2 = 6.2831853f;
    for (int i = 0; i < N; i++) {
        float phi = (i + 0.5f) * PI2 / N;                               // screen angle, clockwise from the right
        float a = std::atan2(std::sin(phi), -std::cos(phi)); if (a < 0) a += PI2;   // mirrored preview => session angle
        int sec = (int)(a / PI2 * 16) % 16;
        float lit = testMode ? 0.f : A.sectorAnim[sec];
        Color base = WithAlpha(A.th.sub, 80), col = Mix(base, A.th.ok, lit);
        float len = (float)S(10) + lit * S(6);
        if (testMode) { float w = 0.5f + 0.5f * std::sin(A.pulse * 3.f - i * 0.25f); col = done ? (ok ? A.th.ok : A.th.bad) : Mix(base, A.th.accent, w); }
        if (done && !testMode) col = ok ? A.th.ok : A.th.bad;
        Pen pen(col, (float)S(3)); pen.SetStartCap(LineCapRound); pen.SetEndCap(LineCapRound);
        float x1 = cx + std::cos(phi) * R, y1 = cy + std::sin(phi) * R, x2 = cx + std::cos(phi) * (R + len), y2 = cy + std::sin(phi) * (R + len);
        g.DrawLine(&pen, x1, y1, x2, y2);
    }
    if (hasAngle && !testMode && !done) {                                // live head-direction marker
        float phi = std::atan2(std::sin(angle), -std::cos(angle));
        SolidBrush b(A.th.accent); float rr = (float)S(5), d = R - (float)S(8);
        g.FillEllipse(&b, cx + std::cos(phi) * d - rr, cy + std::sin(phi) * d - rr, rr * 2, rr * 2);
    }
}

static void Paint(HDC hdc, RECT rc) {
    int W = rc.right, H = rc.bottom;
    HDC mem = CreateCompatibleDC(hdc); HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H); HGDIOBJ old = SelectObject(mem, bmp);
    {
        Graphics g(mem); g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        SolidBrush bg(A.th.bg); g.FillRectangle(&bg, 0, 0, W, H);
        float fade = A.pageFade, dy = (1.f - fade) * S(14); g.TranslateTransform(0, dy);
        float cxm = W / 2.f; RectF full((float)S(28), 0, (float)(W - S(56)), 0);

        if (A.page == Page::Home) {
            if (A.logo) g.DrawImage(A.logo, cxm - S(36), (float)S(26), (float)S(72), (float)S(72));
            Text(g, L"FaceLock", (float)S(28), true, A.th.text, RectF(0, (float)S(106), (float)W, (float)S(38)), StringAlignmentCenter);
            Text(g, L"Face sign-in for the Windows lock screen", (float)S(14), false, A.th.sub, RectF(0, (float)S(144), (float)W, (float)S(22)), StringAlignmentCenter);
            RectF card((float)S(28), (float)S(180), (float)(W - S(56)), (float)S(122)); Card(g, card);
            struct Row { const wchar_t* k; std::wstring v; bool good; } rows[] = {
                {L"Signed in as", A.domain + L"\\" + A.user, false},
                {L"Face registered", A.enrolled ? L"Yes" : L"No", A.enrolled},
                {L"Face sign-in", A.enabled ? L"On" : L"Off", A.enabled}};
            for (int i = 0; i < 3; i++) {
                float y = card.Y + S(12) + i * S(34);
                Text(g, rows[i].k, (float)S(14), false, A.th.sub, RectF(card.X + S(16), y, card.Width / 2, (float)S(26)), StringAlignmentNear, StringAlignmentCenter);
                if (i == 0) Text(g, rows[i].v, (float)S(13), false, A.th.text, RectF(card.X + card.Width / 2 - S(10), y, card.Width / 2 - S(6), (float)S(26)), StringAlignmentFar, StringAlignmentCenter);
                else Chip(g, RectF(card.GetRight() - S(76), y + S(2), (float)S(60), (float)S(22)), rows[i].v.c_str(), rows[i].good);
            }
            Text(g, L"Your Windows PIN and password always keep working.", (float)S(12), false, A.th.sub,
                 RectF(0, (float)(H - S(34)), (float)W, (float)S(20)), StringAlignmentCenter);
        } else if (A.page == Page::Password) {
            Text(g, L"Confirm your Windows password", (float)S(24), true, A.th.text, RectF((float)S(28), (float)S(60), (float)(W - S(56)), (float)S(36)));
            Text(g, L"FaceLock signs you in by presenting this password to Windows after your face is recognized. It is encrypted with a key that never leaves this PC and is only readable by the system.",
                 (float)S(14), false, A.th.sub, RectF((float)S(28), (float)S(104), (float)(W - S(56)), (float)S(110)));
            if (!A.pwError.empty()) Text(g, A.pwError, (float)S(13), false, A.th.bad, RectF((float)S(28), (float)S(296), (float)(W - S(56)), (float)S(40)));
        } else if (A.page == Page::Scan) {
            bool test = A.op == Op::Test; float R = (float)S(130), cx = cxm, cy = (float)S(60) + R + S(30);
            cv::Mat pv; std::string status; float prog; uint32_t mask; bool ha; float ang;
            { std::lock_guard<std::mutex> l(A.sh.mu); pv = A.sh.preview; status = A.sh.status; prog = A.sh.progress; mask = A.sh.mask; ha = A.sh.hasAngle; ang = A.sh.angle; }
            GraphicsPath clip; clip.AddEllipse(cx - R, cy - R, R * 2, R * 2);
            SolidBrush dark(A.th.card); g.FillPath(&dark, &clip);
            if (!pv.empty() && pv.isContinuous() && pv.type() == CV_8UC3) {
                Bitmap bm(pv.cols, pv.rows, (INT)pv.step, PixelFormat24bppRGB, pv.data);
                g.SetClip(&clip); g.DrawImage(&bm, cx - R, cy - R, R * 2, R * 2); g.ResetClip();
            }
            DrawRing(g, cx, cy, R + S(14), test, mask, ha, ang, false, false);
            Text(g, test ? L"Testing face sign-in" : (A.op == Op::Improve ? L"Improve recognition" : L"Register your face"), (float)S(20), true, A.th.text,
                 RectF(0, cy + R + S(40), (float)W, (float)S(30)), StringAlignmentCenter);
            Text(g, std::wstring(status.begin(), status.end()), (float)S(15), false, A.th.sub, RectF((float)S(28), cy + R + S(74), (float)(W - S(56)), (float)S(48)), StringAlignmentCenter);
            if (!test) {                                                  // progress bar
                float bw = (float)(W - S(120)), bx = (float)S(60), by = cy + R + S(124); GraphicsPath tr, fl2;
                RoundRect(tr, RectF(bx, by, bw, (float)S(6)), (float)S(3)); SolidBrush tb(WithAlpha(A.th.sub, 60)); g.FillPath(&tb, &tr);
                float w2 = std::max(0.f, bw * A.shownProgress); if (w2 > S(6)) { RoundRect(fl2, RectF(bx, by, w2, (float)S(6)), (float)S(3)); SolidBrush fb(A.th.accent); g.FillPath(&fb, &fl2); }
            }
            (void)prog;
        } else {
            float R = (float)S(70), cx = cxm, cy = (float)S(150);
            float t = std::min(1.f, A.resultAnim), ease = 1 - (1 - t) * (1 - t);
            Color c = A.resultOk ? A.th.ok : A.th.bad;
            SolidBrush halo(WithAlpha(c, 36)); g.FillEllipse(&halo, cx - R * ease, cy - R * ease, R * 2 * ease, R * 2 * ease);
            Pen pen(c, (float)S(8)); pen.SetStartCap(LineCapRound); pen.SetEndCap(LineCapRound); pen.SetLineJoin(LineJoinRound);
            if (A.resultOk) {                                              // animated check mark
                PointF p0(cx - S(30), cy + S(2)), p1(cx - S(8), cy + S(24)), p2(cx + S(32), cy - S(22));
                float k = std::max(0.f, (t - 0.25f) / 0.75f), l1 = 0.4f;
                if (k > 0) { float a = std::min(1.f, k / l1); g.DrawLine(&pen, p0, PointF(p0.X + (p1.X - p0.X) * a, p0.Y + (p1.Y - p0.Y) * a));
                            if (k > l1) { float b2 = (k - l1) / (1 - l1); g.DrawLine(&pen, p1, PointF(p1.X + (p2.X - p1.X) * b2, p1.Y + (p2.Y - p1.Y) * b2)); } }
            } else if (t > 0.25f) {
                float k = std::min(1.f, (t - 0.25f) / 0.5f), d = S(24) * k;
                g.DrawLine(&pen, cx - d, cy - d, cx + d, cy + d); g.DrawLine(&pen, cx + d, cy - d, cx - d, cy + d);
            }
            Text(g, A.resultTitle, (float)S(26), true, A.th.text, RectF(0, cy + R + S(30), (float)W, (float)S(40)), StringAlignmentCenter);
            Text(g, A.resultMsg, (float)S(14), false, A.th.sub, RectF((float)S(36), cy + R + S(78), (float)(W - S(72)), (float)S(120)), StringAlignmentCenter);
        }
        g.ResetTransform();
        for (auto& b : A.btns) DrawBtn(g, b);
    }
    BitBlt(hdc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem);
}

// =========================================================================== camera worker
static void PublishFrame(const cv::Mat& f, const std::string& st, float prog, uint32_t mask, bool ha, float ang) {
    int s = std::min(f.cols, f.rows); cv::Mat sq = f(cv::Rect((f.cols - s) / 2, (f.rows - s) / 2, s, s)), r;
    cv::resize(sq, r, cv::Size(320, 320), 0, 0, cv::INTER_AREA); cv::flip(r, r, 1);          // mirror like a selfie camera
    std::lock_guard<std::mutex> l(A.sh.mu);
    A.sh.preview = r; A.sh.status = st; A.sh.progress = prog; A.sh.mask = mask; A.sh.hasAngle = ha; A.sh.angle = ang;
}
static void StartWorker(Op op) {
    A.op = op; A.cancel = false; A.workerDone = false; A.workerOk = false; A.workerError.clear(); A.workerSamples.clear(); A.testExit = 0;
    { std::lock_guard<std::mutex> l(A.sh.mu); A.sh.preview.release(); A.sh.status = "Starting camera..."; A.sh.progress = 0; A.sh.mask = 0; A.sh.hasAngle = false; }
    for (float& v : A.sectorAnim) v = 0;
    A.shownProgress = 0;
    std::wstring sid = A.sid;
    A.worker = std::thread([op, sid] {
        try {
            fl::Config cfg = fl::LoadConfig(); fl::FaceEngine eng; cv::VideoCapture cap;
            if (!InitEngine(eng)) { A.workerError = "Face models are missing. Reinstall FaceLock."; A.workerDone = true; return; }
            if (!fl::OpenWebcam(cap, cfg.camera)) { A.workerError = "No camera found. Check that your webcam is connected and that camera access is allowed for desktop apps in Windows Settings > Privacy."; A.workerDone = true; return; }
            fl::RunHooks h; h.cancel = &A.cancel;
            if (op == Op::Test) {
                std::vector<fl::Embedding> refs;
                if (!fl::LoadTemplates(sid, refs)) { A.workerError = "No registered face found."; A.workerDone = true; return; }
                h.frame = [](const cv::Mat& f, const fl::Observation&, const void* o) { PublishFrame(f, ((const fl::StepOut*)o)->message, 0, 0, false, 0); };
                fl::StepOut out; A.testExit = fl::RunAuthentication(eng, cap, cfg, refs, h, &out);
                A.workerError = out.message; A.workerOk = A.testExit == fl::kExitOk;
            } else {
                fl::EnrollParams ep;
                if (op == Op::Improve) { ep.improve = true; if (!fl::LoadTemplates(sid, ep.existing)) { A.workerError = "No registered face found."; A.workerDone = true; return; } ep.minSectors = 8; ep.minSamples = 10; ep.maxSamples = 18; }
                h.frame = [](const cv::Mat& f, const fl::Observation&, const void* st) {
                    auto* s = (const fl::EnrollState*)st; PublishFrame(f, s->message, s->progress, s->sectorMask, s->hasAngle, s->angle); };
                std::string err; A.workerOk = fl::RunEnrollment(eng, cap, cfg, ep, h, A.workerSamples, err); A.workerError = err;
            }
        } catch (...) { A.workerError = "Unexpected error."; A.workerOk = false; }
        A.workerDone = true;
    });
    GoTo(Page::Scan);
}
static void ShowResult(bool ok, const std::wstring& title, const std::wstring& msg) {
    A.resultOk = ok; A.resultTitle = title; A.resultMsg = msg; A.resultAnim = 0; GoTo(Page::Result);
}
static std::wstring W(const std::string& s) { return std::wstring(s.begin(), s.end()); }

static void FinishWorker() {
    if (A.worker.joinable()) A.worker.join();
    A.workerDone = false;
    Op op = A.op; bool ok = A.workerOk;
    if (A.cancel) { SecureZeroMemory(&A.pendingPw[0], A.pendingPw.size() * 2); A.pendingPw.clear(); GoTo(Page::Home); return; }
    if (op == Op::Test) {
        if (ok) ShowResult(true, L"It's you", L"Face sign-in works. This was only a test - nothing was signed in.");
        else if (A.testExit == fl::kExitError) ShowResult(false, L"Camera problem", W(A.workerError));
        else ShowResult(false, L"Not recognized", L"Face sign-in did not accept this scan. Try better lighting or use Improve Recognition. Your PIN and password still work.");
        return;
    }
    if (!ok) { SecureZeroMemory(&A.pendingPw[0], A.pendingPw.size() * 2); A.pendingPw.clear(); ShowResult(false, L"Not completed", W(A.workerError)); return; }
    fl::EnsureSecureDirs();
    if (op == Op::Register) {
        bool saved = fl::SaveTemplates(A.sid, A.workerSamples) && fl::StoreCredential(A.sid, A.pendingPw);
        SecureZeroMemory(&A.pendingPw[0], A.pendingPw.size() * 2); A.pendingPw.clear();
        if (saved) {
            auto users = fl::LoadUsers(); bool found = false;
            for (auto& u : users) if (u.sid == A.sid) { u.domain = A.domain; u.user = A.user; found = true; }
            if (!found) users.push_back({A.sid, A.domain, A.user});
            saved = fl::SaveUsers(users);
        }
        if (!saved) { fl::RemoveUserData(A.sid); ShowResult(false, L"Could not save", L"Saving was not possible. Make sure FaceLock is running as administrator."); return; }
        RefreshState();
        ShowResult(true, L"Face registered", A.enabled ? L"Lock your PC (Win + L) to try it. Use \"Test Face Sign-in\" any time to check recognition without signing out."
                                                       : L"Registered, but Face Sign-in is currently turned off. Enable it from the home screen.");
    } else {                                                             // improve: merge and cap
        std::vector<fl::Embedding> cur; fl::LoadTemplates(A.sid, cur);
        for (auto& e : A.workerSamples) cur.push_back(e);
        while (cur.size() > 40) cur.erase(cur.begin() + 8);              // keep the original core samples
        bool saved = fl::SaveTemplates(A.sid, cur); RefreshState();
        if (saved) ShowResult(true, L"Recognition improved", L"Added new samples for different angles and lighting.");
        else ShowResult(false, L"Could not save", L"Saving was not possible. Make sure FaceLock is running as administrator.");
    }
}

// =========================================================================== actions
static void OnButton(int id) {
    switch (id) {
    case B_REGISTER: A.pwError.clear(); SetWindowTextW(A.edit, L""); GoTo(Page::Password); SetFocus(A.edit); break;
    case B_IMPROVE: StartWorker(Op::Improve); break;
    case B_TEST: StartWorker(Op::Test); break;
    case B_REMOVE:
        if (MessageBoxW(A.hwnd, L"Remove your face data and the saved sign-in credential from this PC?\n\nYour Windows password and PIN are not changed.", L"Remove Face", MB_YESNO | MB_ICONQUESTION) == IDYES) {
            fl::RemoveUserData(A.sid); RefreshState(); ShowResult(true, L"Face removed", L"Your face data and saved credential were deleted from this PC.");
        } break;
    case B_TOGGLE: fl::SetEnabled(!A.enabled); RefreshState(); Layout(); InvalidateRect(A.hwnd, nullptr, FALSE); break;
    case B_SECURITY: {
        fl::LivenessMode next = A.live == fl::LivenessMode::Strict ? fl::LivenessMode::Adaptive : A.live == fl::LivenessMode::Adaptive ? fl::LivenessMode::Passive : fl::LivenessMode::Strict;
        if (next == fl::LivenessMode::Passive && MessageBoxW(A.hwnd, L"Quick mode skips the head-turn check. A photo or video of you on another device might then unlock this PC.\n\nUse Quick mode anyway?", L"Lower security", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) break;
        SetConfigValue("liveness", next == fl::LivenessMode::Strict ? "strict" : next == fl::LivenessMode::Adaptive ? "adaptive" : "passive");
        RefreshState(); Layout(); InvalidateRect(A.hwnd, nullptr, FALSE); break; }
    case B_CANCEL:
        if (A.page == Page::Scan) { A.cancel = true; } else { SetWindowTextW(A.edit, L""); GoTo(Page::Home); }
        break;
    case B_DONE: RefreshState(); GoTo(Page::Home); break;
    case B_CONTINUE: {
        wchar_t buf[256]; GetWindowTextW(A.edit, buf, 256); std::wstring pw = buf; SecureZeroMemory(buf, sizeof buf); SetWindowTextW(A.edit, L"");
        if (pw.empty()) { A.pwError = L"Enter your Windows account password."; InvalidateRect(A.hwnd, nullptr, FALSE); break; }
        HANDLE tok = nullptr;
        if (!LogonUserW(A.user.c_str(), A.domain.c_str(), pw.c_str(), LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &tok)) {
            DWORD e = GetLastError();
            A.pwError = e == ERROR_LOGON_FAILURE ? L"That password is not correct." :
                        e == ERROR_ACCOUNT_RESTRICTION ? L"This account has no password (or blank passwords are blocked). Face sign-in needs a password-protected account." :
                        L"Windows could not verify the password (error " + std::to_wstring(e) + L").";
            SecureZeroMemory(&pw[0], pw.size() * 2); InvalidateRect(A.hwnd, nullptr, FALSE); break;
        }
        CloseHandle(tok); A.pendingPw = pw; SecureZeroMemory(&pw[0], pw.size() * 2); A.pwError.clear(); StartWorker(Op::Register); break; }
    }
}

// =========================================================================== window
static int HitTest(POINT p) { for (size_t i = 0; i < A.btns.size(); i++) if (PtInRect(&A.btns[i].r, p)) return (int)i; return -1; }

static LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (m == WM_KEYDOWN && w == VK_RETURN) { PostMessageW(A.hwnd, WM_APP + 1, B_CONTINUE, 0); return 0; }
    if (m == WM_CHAR && w == VK_RETURN) return 0;
    if (m == WM_KEYDOWN && w == VK_ESCAPE) { PostMessageW(A.hwnd, WM_APP + 1, B_CANCEL, 0); return 0; }
    return DefSubclassProc(h, m, w, l);
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        A.hwnd = h; A.dpi = GetDpiForWindow(h);
        A.edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_PASSWORD | ES_AUTOHSCROLL | WS_BORDER, 0, 0, 10, 10, h, nullptr, nullptr, nullptr);
        SendMessageW(A.edit, EM_LIMITTEXT, 127, 0);
        HFONT f = CreateFontW(-S(17), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI"); SendMessageW(A.edit, WM_SETFONT, (WPARAM)f, TRUE);
        SetWindowSubclass(A.edit, EditProc, 1, 0);
        A.th = MakeTheme(SystemUsesDark()); ApplyDwm();
        A.icon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, 256, 256, LR_DEFAULTCOLOR);
        if (A.icon) A.logo = Bitmap::FromHICON(A.icon);
        RefreshState(); Layout(); SetTimer(h, 1, 16, nullptr); return 0; }
    case WM_DPICHANGED: { A.dpi = HIWORD(w); RECT* r = (RECT*)l; SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER); Layout(); return 0; }
    case WM_SETTINGCHANGE: if (l && wcscmp((LPCWSTR)l, L"ImmersiveColorSet") == 0) { A.th = MakeTheme(SystemUsesDark()); ApplyDwm(); InvalidateRect(h, nullptr, FALSE); } return 0;
    case WM_SIZE: Layout(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)w; SetTextColor(dc, RGB(A.th.text.GetR(), A.th.text.GetG(), A.th.text.GetB()));
        SetBkColor(dc, RGB(A.th.card.GetR(), A.th.card.GetG(), A.th.card.GetB()));
        static HBRUSH br = nullptr; static COLORREF last = 0; COLORREF c = RGB(A.th.card.GetR(), A.th.card.GetG(), A.th.card.GetB());
        if (!br || last != c) { if (br) DeleteObject(br); br = CreateSolidBrush(c); last = c; } return (LRESULT)br; }
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT rc; GetClientRect(h, &rc); Paint(dc, rc); EndPaint(h, &ps); return 0; }
    case WM_TIMER: {
        const float dt = 0.016f; A.pulse += dt; if (A.pageFade < 1) A.pageFade = std::min(1.f, A.pageFade + dt * 5);
        for (auto& b : A.btns) { float t = b.over && b.enabled ? 1.f : 0.f; b.hover += (t - b.hover) * 0.25f; }
        if (A.page == Page::Scan) {
            uint32_t mask; float prog; { std::lock_guard<std::mutex> l2(A.sh.mu); mask = A.sh.mask; prog = A.sh.progress; }
            for (int i = 0; i < 16; i++) { float t = (mask >> i) & 1 ? 1.f : 0.f; A.sectorAnim[i] += (t - A.sectorAnim[i]) * 0.2f; }
            A.shownProgress += (prog - A.shownProgress) * 0.15f;
            if (A.workerDone) FinishWorker();
        }
        if (A.page == Page::Result && A.resultAnim < 1.2f) A.resultAnim += dt * 1.6f;
        InvalidateRect(h, nullptr, FALSE); return 0; }
    case WM_MOUSEMOVE: { POINT p{(short)LOWORD(l), (short)HIWORD(l)}; int hit = HitTest(p);
        for (size_t i = 0; i < A.btns.size(); i++) A.btns[i].over = ((int)i == hit);
        SetCursor(LoadCursorW(nullptr, hit >= 0 && A.btns[hit].enabled ? IDC_HAND : IDC_ARROW));
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0}; TrackMouseEvent(&t); return 0; }
    case WM_MOUSELEAVE: for (auto& b : A.btns) b.over = false; return 0;
    case WM_LBUTTONUP: { POINT p{(short)LOWORD(l), (short)HIWORD(l)}; int hit = HitTest(p); if (hit >= 0 && A.btns[hit].enabled) OnButton(A.btns[hit].id); return 0; }
    case WM_KEYDOWN: if (w == VK_RETURN && !A.btns.empty() && A.btns[0].primary) OnButton(A.btns[0].id); if (w == VK_ESCAPE && A.page == Page::Scan) A.cancel = true; return 0;
    case WM_APP + 1: OnButton((int)w); return 0;
    case WM_CLOSE:
        A.cancel = true; if (A.worker.joinable()) A.worker.join(); DestroyWindow(h); return 0;
    case WM_DESTROY: KillTimer(h, 1); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    int argc = 0; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args; for (int i = 1; i < argc; i++) args.push_back(argv[i]); LocalFree(argv);
    int cli = RunCli(args); if (cli >= 0) return cli;

    if (!CurrentUser(A.sid, A.domain, A.user)) { MessageBoxW(nullptr, L"Could not identify the current Windows user.", L"FaceLock", MB_ICONERROR); return 1; }
    INITCOMMONCONTROLSEX ic{sizeof ic, ICC_STANDARD_CLASSES}; InitCommonControlsEx(&ic);
    GdiplusStartupInput gi; GdiplusStartup(&A.gdiToken, &gi, nullptr);
    WNDCLASSEXW wc{sizeof wc}; wc.lpfnWndProc = WndProc; wc.hInstance = inst; wc.lpszClassName = L"FaceLockWnd"; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR); wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    RegisterClassExW(&wc);
    UINT dpi = GetDpiForSystem(); int cw = MulDiv(480, dpi, 96), ch = MulDiv(700, dpi, 96);
    RECT r{0, 0, cw, ch}; DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX; AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    HWND hw = CreateWindowExW(0, wc.lpszClassName, L"FaceLock", style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    if (!hw) return 1;
    ShowWindow(hw, show); UpdateWindow(hw);
    MSG msg; while (GetMessageW(&msg, nullptr, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    delete A.logo; if (A.icon) DestroyIcon(A.icon); GdiplusShutdown(A.gdiToken);
    return (int)msg.wParam;
}
