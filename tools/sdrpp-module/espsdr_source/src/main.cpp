/* ЕФІР — модуль-джерело для SDR++: підключення до плати ES3C28P НАПРЯМУ через USB (без окремого моста).
 * Відкриває серійний порт плати, веде протокол IQS (той самий, що й esp-sdr-bridge), віддає комплексний потік у SDR++.
 * Перенесено з esp-sdr-bridge/bridge.py (ESPARGOS, GPL-3.0; Turbo Mode — Zoltan Doczi, z2labs.io). */
#include <utils/flog.h>
#include <module.h>
#include <signal_path/source.h>
#include <core.h>
#include <gui/smgui.h>
#include <utils/optionlist.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>
#include <cstring>
#include <cmath>
#include <dirent.h>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <poll.h>

namespace sigpath { extern SourceManager sourceManager; }

#define CONCAT(a, b) ((std::string(a) + b).c_str())

SDRPP_MOD_INFO{
    /* Name:            */ "espsdr_source",
    /* Description:     */ "ESP32-S3 ESP-SDR direct serial source (no bridge)",
    /* Author:          */ "ЕФІР",
    /* Version:         */ 1, 0, 0,
    /* Max instances    */ 1
};

ConfigManager config;

// ---- протокол IQS ----
static const int    MODE = 2;               // FIR з гетеродином на fs/4
static const int    RATE_CODE = 6;          // 16 MS/s кільце
struct RateInfo { double sr; int dec; int bits; const char* txt; };
static const RateInfo RATES[] = {
    {250000.0, 64,  8,  "250 kHz"},
    {125000.0, 128, 16, "125 kHz"},
    {62500.0,  256, 16, "62.5 kHz"},
};
static const double LO_MIN_MHZ = 1840.0, LO_MAX_MHZ = 2720.0; // межі гетеродина плати (замір)
static const double IF_KHZ = 4000.0;        // fs/4 при 16 MS/s

// крива підсилення S3 (індекс -> дБ) і зсув 8-бітного потоку (як у мосту)
static double s3_gain_db(int idx) {
    static const double gx[] = {0,10,20,40,50,60,70,82}, gy[] = {0.0,10.3,21.1,30.2,41.9,51.3,61.3,73.3};
    if (idx <= gx[0]) return gy[0];
    for (int i = 1; i < 8; i++) if (idx <= gx[i]) return gy[i-1] + (gy[i]-gy[i-1])*(idx-gx[i-1])/(gx[i]-gx[i-1]);
    return gy[7];
}
static int out_shift(int idx) {
    int s = (int)lround(4.0 - (51.3 - s3_gain_db(idx)) / 6.02);
    return s < 0 ? 0 : s > 4 ? 4 : s;
}

// CRC32 (IEEE, сумісний із zlib.crc32)
static uint32_t crc32_buf(const uint8_t* p, size_t n) {
    static uint32_t tab[256]; static bool init = false;
    if (!init) { for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1; tab[i] = c; } init = true; }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = tab[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

class ESPSDRSourceModule : public ModuleManager::Instance {
public:
    ESPSDRSourceModule(std::string name) {
        this->name = name;
        for (auto& r : RATES) samplerates.define(r.sr, r.txt, r.sr);
        srId = 0;
        config.acquire();
        if (config.conf.contains("port")) { std::string s = config.conf["port"]; strncpy(portPath, s.c_str(), sizeof(portPath)-1); }
        if (config.conf.contains("gain")) gain = config.conf["gain"];
        if (config.conf.contains("sampleRate")) { double sr = config.conf["sampleRate"]; if (samplerates.keyExists(sr)) srId = samplerates.keyId(sr); }
        config.release();
        sampleRate = samplerates[srId];
        refreshPorts();
        handler.ctx = this;
        handler.selectHandler = menuSelected;
        handler.deselectHandler = menuDeselected;
        handler.menuHandler = menuHandler;
        handler.startHandler = start;
        handler.stopHandler = stop;
        handler.tuneHandler = tune;
        handler.stream = &stream;
        sigpath::sourceManager.registerSource("ESP-SDR (serial)", &handler);
    }
    ~ESPSDRSourceModule() { stop(this); sigpath::sourceManager.unregisterSource("ESP-SDR (serial)"); }
    void postInit() {}
    void enable() { enabled = true; }
    void disable() { enabled = false; }
    bool isEnabled() { return enabled; }

private:
    void refreshPorts() {
        portList.clear(); portNames.clear();
        DIR* d = opendir("/dev");
        if (d) { struct dirent* e; while ((e = readdir(d))) { std::string n = e->d_name;
            if (n.rfind("cu.usbmodem",0)==0 || n.rfind("cu.usbserial",0)==0 || n.rfind("ttyACM",0)==0 || n.rfind("ttyUSB",0)==0)
                portList.push_back("/dev/" + n); } closedir(d); }
        for (auto& p : portList) portNames.define(p, p, p);
        if (portPath[0] && portNames.keyExists(std::string(portPath))) portId = portNames.keyId(std::string(portPath));
        else if (!portList.empty()) { portId = 0; strncpy(portPath, portList[0].c_str(), sizeof(portPath)-1); }
    }

    static void menuSelected(void* ctx) { ESPSDRSourceModule* _this = (ESPSDRSourceModule*)ctx; core::setInputSampleRate(_this->sampleRate); }
    static void menuDeselected(void* ctx) {}

    static void start(void* ctx) {
        ESPSDRSourceModule* _this = (ESPSDRSourceModule*)ctx;
        if (_this->running) return;
        _this->fd = _this->openPort(_this->portPath);
        if (_this->fd < 0) { flog::error("ESP-SDR: не вдалося відкрити порт {}", _this->portPath); return; }
        _this->running = true;
        _this->needReconf = true;
        _this->workerThread = std::thread(&ESPSDRSourceModule::worker, _this);
        flog::info("ESP-SDR: старт на {} {} kS/s", _this->portPath, (int)(_this->sampleRate/1000));
    }
    static void stop(void* ctx) {
        ESPSDRSourceModule* _this = (ESPSDRSourceModule*)ctx;
        if (!_this->running) return;
        _this->running = false;
        _this->stream.stopWriter();
        if (_this->workerThread.joinable()) _this->workerThread.join();
        _this->stream.clearWriteStop();
        if (_this->fd >= 0) { ::close(_this->fd); _this->fd = -1; }
        flog::info("ESP-SDR: стоп");
    }
    static void tune(double freq, void* ctx) {
        ESPSDRSourceModule* _this = (ESPSDRSourceModule*)ctx;
        _this->freq = freq;
        { std::lock_guard<std::mutex> lk(_this->mtx); _this->needReconf = true; }
    }

    int openPort(const char* path) {
        int f = ::open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (f < 0) return -1;
        // НЕ піднімати DTR/RTS (інакше ESP32-S3 йде в завантажувач)
        int bits = TIOCM_DTR | TIOCM_RTS; ioctl(f, TIOCMBIC, &bits);
        struct termios t; tcgetattr(f, &t); cfmakeraw(&t);
        t.c_cflag |= (CLOCAL | CREAD); t.c_cflag &= ~CRTSCTS;
        t.c_cc[VMIN] = 0; t.c_cc[VTIME] = 0;
        cfsetispeed(&t, B115200); cfsetospeed(&t, B115200); // USB Serial/JTAG ігнорує швидкість
        tcsetattr(f, TCSANOW, &t);
        int fl = fcntl(f, F_GETFL); fcntl(f, F_SETFL, fl & ~O_NONBLOCK);
        return f;
    }
    // читати з таймаутом
    int rd(uint8_t* buf, int n, int timeoutMs) {
        struct pollfd pfd{fd, POLLIN, 0};
        if (poll(&pfd, 1, timeoutMs) <= 0) return 0;
        int r = ::read(fd, buf, n); return r < 0 ? 0 : r;
    }
    void cmd(const char* c) { if (fd < 0) return; std::string s = std::string(c) + "\n"; ::write(fd, s.data(), s.size());
        uint8_t b[256]; int64_t end = nowMs() + 1500; while (nowMs() < end) { int r = rd(b,256,200); if (r>0){ /* чекаємо OK/ERR */ std::string v((char*)b,r); if (v.find("OK")!=std::string::npos||v.find("ERR")!=std::string::npos) break; } } }
    static int64_t nowMs() { struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts); return ts.tv_sec*1000 + ts.tv_nsec/1000000; }

    void stopStream() {
        if (fd < 0) return;
        ::write(fd, "\n", 1);
        uint8_t b[65536]; int64_t end = nowMs() + 2000; std::string acc;
        while (nowMs() < end) { int r = rd(b,sizeof(b),200); if (r>0) acc.append((char*)b,r);
            size_t p = acc.rfind("IQSEND"); if (p!=std::string::npos && acc.rfind("\n")>p) break; }
        // спорожнити
        while (rd(b,sizeof(b),50) > 0) {}
    }

    void configure() {
        const RateInfo& r = RATES[srId];
        double fk = round(freq / 1000.0);
        double lo_khz = fk - IF_KHZ;                       // гетеродин на fs/4 нижче
        double lo_mhz = floor(lo_khz / 1000.0);
        if (lo_mhz < LO_MIN_MHZ) lo_mhz = LO_MIN_MHZ;
        if (lo_mhz > LO_MAX_MHZ) lo_mhz = LO_MAX_MHZ;
        int khz = (int)(lo_khz - lo_mhz*1000.0); if (khz < 0) khz = 0; if (khz > 999) khz = 999;
        int sh = r.bits == 8 ? out_shift(gain) : 0;
        char c[64];
        snprintf(c,sizeof(c),"FREQ %d", (int)lo_mhz); cmd(c);
        snprintf(c,sizeof(c),"FOFS %d", khz); cmd(c);
        snprintf(c,sizeof(c),"GAIN MANUAL %d", gain); cmd(c);
        snprintf(c,sizeof(c),"IQS 0 %d %d %d %d %d\n", r.dec, r.bits, RATE_CODE, sh, MODE);
        ::write(fd, c, strlen(c));
        curShift = sh; curBits = r.bits; curDec = r.dec; fresh = true; nextIdx = -1; dc_re = dc_im = 0.0f;
    }

    void worker() {
        // після відкриття — дочекатися тиші й спорожнити (плата могла щось друкувати)
        uint8_t tmp[4096]; int64_t t0 = nowMs(); while (nowMs()-t0 < 1200) { if (rd(tmp,sizeof(tmp),100)<=0 && nowMs()-t0>400) break; }
        std::string buf;
        while (running) {
            bool reconf; { std::lock_guard<std::mutex> lk(mtx); reconf = needReconf; needReconf = false; }
            if (reconf) { stopStream(); buf.clear(); configure(); }
            uint8_t rb[65536]; int r = rd(rb, sizeof(rb), 100);
            if (r > 0) buf.append((char*)rb, r);
            // розбирати кадри IQS1
            for (;;) {
                size_t i = buf.find("IQS1");
                if (i == std::string::npos) { if (buf.size() > 4) buf.erase(0, buf.size()-4); break; }
                if (buf.size() - i < 24) { if (i) buf.erase(0, i); break; }
                const uint8_t* h = (const uint8_t*)buf.data() + i;
                uint16_t ns   = h[16] | (h[17]<<8);
                uint8_t  bits = h[18];
                uint16_t dd   = h[20] | (h[21]<<8);
                uint64_t sidx; memcpy(&sidx, h+8, 8);
                uint32_t fr;   memcpy(&fr,   h+4, 4);
                int bytesPerSamp = bits == 8 ? 1 : 2;
                size_t payload = (size_t)ns * 2 * bytesPerSamp;
                size_t total = 24 + payload + 4;
                if (buf.size() - i < total) { if (i) buf.erase(0, i); break; }
                const uint8_t* blob = h;
                uint32_t crc = crc32_buf(blob, 24 + payload);
                uint32_t want; memcpy(&want, blob + 24 + payload, 4);
                if (crc == want && bits == curBits && dd == (uint16_t)curDec) {
                    if (fresh) { if (fr == 0) fresh = false; }
                    if (!fresh) {
                        if (nextIdx >= 0 && (int64_t)sidx != nextIdx) { /* пропуск — лишаємо як є */ }
                        nextIdx = (int64_t)sidx + ns;
                        pushSamples(blob + 24, ns, bits, curShift);
                    }
                }
                buf.erase(0, i + total);
            }
        }
    }

    void pushSamples(const uint8_t* p, int ns, int bits, int sh) {
        float scale = (float)(1 << sh) / 32768.0f;
        for (int k = 0; k < ns; k++) {
            float iq[2];
            for (int c = 0; c < 2; c++) {
                int raw; if (bits == 8) raw = (int8_t)p[k*2 + c]; else { const int16_t* q = (const int16_t*)p; raw = q[k*2 + c]; }
                iq[c] = raw * scale;
            }
            // прибрати залишковий DC і спряжити (RF вище LO — від'ємний)
            dc_re = 0.98f*dc_re + 0.02f*iq[0]; dc_im = 0.98f*dc_im + 0.02f*iq[1];
            stream.writeBuf[k].re =  (iq[0] - dc_re);
            stream.writeBuf[k].im = -(iq[1] - dc_im);
        }
        if (!stream.swap(ns)) { /* зупинено */ }
    }

    static void menuHandler(void* ctx) {
        ESPSDRSourceModule* _this = (ESPSDRSourceModule*)ctx;
        if (_this->running) SmGui::BeginDisabled();
        SmGui::FillWidth(); SmGui::ForceSync();
        if (SmGui::Combo(CONCAT("##_espsdr_port_", _this->name), &_this->portId, _this->portNames.txt)) {
            strncpy(_this->portPath, _this->portList[_this->portId].c_str(), sizeof(_this->portPath)-1);
            config.acquire(); config.conf["port"] = std::string(_this->portPath); config.release(true);
        }
        SmGui::SameLine();
        if (SmGui::Button(CONCAT("Refresh##_espsdr_ref_", _this->name))) _this->refreshPorts();
        SmGui::LeftLabel("Rate"); SmGui::FillWidth();
        if (SmGui::Combo(CONCAT("##_espsdr_sr_", _this->name), &_this->srId, _this->samplerates.txt)) {
            _this->sampleRate = _this->samplerates[_this->srId]; core::setInputSampleRate(_this->sampleRate);
            config.acquire(); config.conf["sampleRate"] = _this->sampleRate; config.release(true);
        }
        if (_this->running) SmGui::EndDisabled();
        SmGui::LeftLabel("Gain"); SmGui::FillWidth();
        if (SmGui::SliderInt(CONCAT("##_espsdr_gain_", _this->name), &_this->gain, 0, 82, SmGui::FMT_STR_NONE)) {
            config.acquire(); config.conf["gain"] = _this->gain; config.release(true);
            if (_this->running) { std::lock_guard<std::mutex> lk(_this->mtx); _this->needReconf = true; }
        }
    }

    std::string name;
    bool enabled = true;
    dsp::stream<dsp::complex_t> stream;
    double sampleRate;
    SourceManager::SourceHandler handler;
    std::thread workerThread;
    std::atomic<bool> running{false};
    double freq = 2450e6;
    int fd = -1;
    std::mutex mtx;
    bool needReconf = false;
    // стан потоку
    bool fresh = true; int64_t nextIdx = -1; int curShift = 0, curBits = 8, curDec = 64;
    float dc_re = 0, dc_im = 0;
    // GUI
    char portPath[256] = "";
    int portId = 0, srId = 0, gain = 60;
    std::vector<std::string> portList;
    OptionList<std::string, std::string> portNames;
    OptionList<double, double> samplerates;
};

MOD_EXPORT void _INIT_() {
    config.setPath(core::args["root"].s() + "/espsdr_source_config.json");
    config.load(json({}));
    config.enableAutoSave();
}
MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) { return new ESPSDRSourceModule(name); }
MOD_EXPORT void _DELETE_INSTANCE_(ModuleManager::Instance* inst) { delete (ESPSDRSourceModule*)inst; }
MOD_EXPORT void _END_() { config.disableAutoSave(); config.save(); }
