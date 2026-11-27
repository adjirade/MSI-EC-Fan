/*
 * MSIFanSMC — VirtualSMC plugin that publishes MSI laptop fan RPM as SMC fan slots.
 *
 * Laptop dGPUs do not own the cooler: the fans hang off the MSI embedded controller,
 * which the NVIDIA driver never reports (kern.nvgpufancount stays 0). This kext reads
 * EC bytes through the read-only ACPI methods that SSDT-MSI-FAN.aml declares and
 * publishes the result as FNum / F0Ac / F1Ac so iStat Menus and SMCNvidiaGPUStatus
 * can show it.
 *
 * Nothing is written to the EC, so fan curves and Cooler Boost stay untouched.
 *
 * Two placements are probed, because an EmbeddedControl OperationRegion only reaches
 * the EC when its address-space handler is found walking up from the region's node:
 *   set A  \_SB.ECFN  methods TEMP / FIDn / FAND / FANG / BLxx
 *   set B  \_SB.PC00.LPCB.EC  (real EC node)  methods MFTC / MFFn / MFDn / MFBn
 * The first set whose temperature read looks sane wins and is reported below.
 *
 * Measured on this Katana 15 B13VFK (EC firmware 1585): set B works (tempEC 70-77,
 * fw 1585) and the tach counts live at 0xC8/0xC9 (CPU fan) and 0xCA/0xCB (GPU fan)
 * as big-endian pairs — the 1585EMS1 carrier is one of the boards documented to use
 * the wide 16-bit layout instead of the 0xCA..0xCD single bytes. MSI Center's own
 * formula is RPM = 480000 / count (60000000 / (count * 2 * 62.5)); the older 478000
 * figure came from HWiNFO and reads 0.4 % low.
 *
 * Diagnostics (read while the system runs):
 *   sysctl kern.msifanctrl   which device/set was used, EC controls, duties
 *   sysctl kern.msifanblk    raw byte block 0xC0..0xCF
 *   sysctl kern.msifanrpm0   fan 1 RPM (kern.msifanrpm1 for fan 2)
 *   sysctl kern.msifanraw0   raw tach counts used for fan 1/2
 *   sysctl kern.msifanboost Cooler Boost bit (EC 0x98 bit 7, per msi-ec), -1 when unreadable
 */

#include <IOKit/IOService.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/acpi/IOACPIPlatformDevice.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSSymbol.h>
#include <libkern/c++/OSIterator.h>
#include <sys/sysctl.h>
#include <libkern/libkern.h>
#include <string.h>

#include <VirtualSMCSDK/kern_vsmcapi.hpp>
#include <Headers/kern_util.hpp>

#define MSIFAN_LOG(fmt, ...) do { IOLog("MSIFanSMC: " fmt "\n", ##__VA_ARGS__); } while (0)

/* 480000 is MSI Center's formula: 60000000 / (count * 2 * 62.5) — the EC counts
 * 62.5 us ticks between two tacho pulses, two pulses per revolution. */
static const UInt32 kMsiTachNumerator = 480000;
static const UInt32 kMsiTachMaxRpm    = 8000;
static const int    kMsiTachMinRpm    = 240;

static int gFanCount = 0;
static int gRpm[2]   = {0, 0};
static int gDuty[2]  = {-1, -1};
static int gRaw[2]   = {0, 0};
static int gBlock[16];
static int gTemp = -1;
static int gBoost = -1;          /* EC 0x98 bit 7: 1 = Cooler Boost on */
static int gFw[4]  = {-1, -1, -1, -1};
static char gCtrlText[128] = "";
static char gBlockText[96] = "";

/* ---- sysctls ------------------------------------------------------------------------------------ */

SYSCTL_INT(_kern, OID_AUTO, msifanrpm0, CTLFLAG_RD, &gRpm[0], 0, "MSI EC fan 1 RPM");
SYSCTL_INT(_kern, OID_AUTO, msifanrpm1, CTLFLAG_RD, &gRpm[1], 0, "MSI EC fan 2 RPM");
SYSCTL_INT(_kern, OID_AUTO, msifanraw0, CTLFLAG_RD, &gRaw[0], 0, "MSI EC fan 1 raw tach count");
SYSCTL_INT(_kern, OID_AUTO, msifanraw1, CTLFLAG_RD, &gRaw[1], 0, "MSI EC fan 2 raw tach count");
SYSCTL_INT(_kern, OID_AUTO, msifanec, CTLFLAG_RD, &gTemp, 0, "MSI EC CPU temperature (control read)");
SYSCTL_INT(_kern, OID_AUTO, msifanboost, CTLFLAG_RD, &gBoost, 0, "MSI EC Cooler Boost bit (0x98 bit 7)");
SYSCTL_STRING(_kern, OID_AUTO, msifanctrl, CTLFLAG_RD, gCtrlText, sizeof gCtrlText, "MSI EC controls");
SYSCTL_STRING(_kern, OID_AUTO, msifanblk, CTLFLAG_RD, gBlockText, sizeof gBlockText, "MSI EC 0xC0..0xCF raw block");

/* ---- SMC values --------------------------------------------------------------------------------- */

class FanNumValue : public VirtualSMCValue {
protected:
    SMC_RESULT readAccess() override {
        UInt8 n = (UInt8)(gFanCount > 0 ? gFanCount : 2);
        memcpy(data, &n, sizeof n);
        return SmcSuccess;
    }
};

class FanRpmValue : public VirtualSMCValue {
    unsigned int fIndex;
public:
    explicit FanRpmValue(unsigned int index) : fIndex(index) {}
protected:
    SMC_RESULT readAccess() override {
        int rpm = fIndex < 2 ? gRpm[fIndex] : 0;
        if (rpm < 0 || rpm > (int)kMsiTachMaxRpm) rpm = 0;
        *reinterpret_cast<uint16_t *>(data) = VirtualSMCAPI::encodeIntFp(SmcKeyTypeFpe2, (uint16_t)rpm);
        return SmcSuccess;
    }
};

class FanTextValue : public VirtualSMCValue {
    const char *fText;
public:
    explicit FanTextValue(const char *text) : fText(text) {}
protected:
    SMC_RESULT readAccess() override {
        size_t n = strlen(fText);
        if (n > 32) n = 32;
        memset(data, ' ', 32);
        memcpy(data, fText, n);
        return SmcSuccess;
    }
};

class MSIFanSMC : public IOService {
    OSDeclareDefaultStructors(MSIFanSMC)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;

    static bool vsmcNotificationHandler(void *self, void *refCon, IOService *vsmc, IONotifier *notifier);

private:
    VirtualSMCAPI::Plugin vsmcPlugin {
        "MSIFanSMC", parseModuleVersion("1.0.0"), VirtualSMCAPI::Version,
    };
    IONotifier *vsmcNotifier {nullptr};
    IOACPIPlatformDevice *fDevFN {nullptr};   /* \_SB.ECFN                — set A */
    IOACPIPlatformDevice *fDevEC {nullptr};   /* \_SB.PC00.LPCB.EC        — set B */
    IOWorkLoop *fWorkloop {nullptr};
    IOTimerEventSource *fTimer {nullptr};
    bool fSysctls {false};
    bool fMissingLogged {false};
    unsigned int fTicks {0};
    char fGoodSet {0};          /* 0 = none yet, 'A' = ECFN, 'B' = real EC node */
    char fLastFail {0};

    static void onTimer(OSObject *owner, IOTimerEventSource *src);
    bool findDevices();
    IOACPIPlatformDevice *deviceForSet(char set);
    bool readByte(IOACPIPlatformDevice *dev, const char *method, int &out);
    bool probeSet(char set, bool announce);
    void registerSysctls();
    void tick();
};

OSDefineMetaClassAndStructors(MSIFanSMC, IOService)

bool MSIFanSMC::findDevices()
{
    /* Look the meta class up by name instead of using the IOACPIPlatformDevice
     * gMetaClass global: when the injected kext is linked before IOACPIFamily's
     * symbols are bound, that global held a wild pointer and faulted the kernel
     * (panic at findEC, uptime 0.77 s). */
    const OSSymbol *acpiClassName = OSSymbol::withCString("IOACPIPlatformDevice");
    if (!acpiClassName) return false;
    const OSMetaClass *acpiMeta = OSMetaClass::getMetaClassWithName(acpiClassName);
    acpiClassName->release();
    if (!acpiMeta) {
        if (!fMissingLogged) {
            fMissingLogged = true;
            MSIFAN_LOG("IOACPIPlatformDevice class not registered yet");
        }
        return false;
    }

    OSDictionary *match = IOService::serviceMatching("IOACPIPlatformDevice");
    if (!match) return false;

    OSIterator *iter = IOService::getMatchingServices(match);
    if (iter) {
        while (OSObject *obj = iter->getNextObject()) {
            IOService *svc = OSDynamicCast(IOService, obj);
            if (!svc) continue;
            const char *name = svc->getName();
            if (!name) continue;
            if (fDevFN && fDevEC) break;
            bool wantFN = !fDevFN && strcmp(name, "ECFN") == 0;
            bool wantEC = !fDevEC && strcmp(name, "EC") == 0;
            if (!wantFN && !wantEC) continue;
            OSMetaClassBase *base = OSMetaClassBase::safeMetaCast(obj, acpiMeta);
            auto *dev = reinterpret_cast<IOACPIPlatformDevice *>(base);
            if (!dev) continue;
            dev->retain();
            if (wantFN) fDevFN = dev; else fDevEC = dev;
        }
        iter->release();
    }
    match->release();

    if (fDevFN || fDevEC)
        MSIFAN_LOG("devices: ECFN=%d EC=%d", fDevFN ? 1 : 0, fDevEC ? 1 : 0);
    return fDevFN != nullptr || fDevEC != nullptr;
}

IOACPIPlatformDevice *MSIFanSMC::deviceForSet(char set)
{
    return set == 'A' ? fDevFN : fDevEC;
}

bool MSIFanSMC::readByte(IOACPIPlatformDevice *dev, const char *method, int &out)
{
    out = -1;
    if (!dev) return false;
    UInt32 value = 0;
    if (dev->evaluateInteger(method, &value) != kIOReturnSuccess) return false;
    out = (int)(value & 0xFF);
    return true;
}

bool MSIFanSMC::probeSet(char set, bool announce)
{
    IOACPIPlatformDevice *dev = deviceForSet(set);
    if (!dev) return false;

    /* Temperature is the control: a plausible value proves both that the method
     * resolves and that the EmbeddedControl region reaches the real EC. */
    int temp = -1;
    if (!readByte(dev, set == 'A' ? "TEMP" : "MFTC", temp)) return false;
    if (temp < 0 || temp > 150) return false;

    int fw[4] = {-1, -1, -1, -1}, duty[2] = {-1, -1};
    for (unsigned int i = 0; i < 4; i++) {
        char m[8];
        if (set == 'A') snprintf(m, sizeof m, "FID%u", i);
        else            snprintf(m, sizeof m, "MFF%u", i);
        readByte(dev, m, fw[i]);
    }
    if (set == 'A') {
        readByte(dev, "FAND", duty[0]);
        readByte(dev, "FANG", duty[1]);
    } else {
        readByte(dev, "MFD0", duty[0]);
        readByte(dev, "MFD1", duty[1]);
    }

    /* Cooler Boost: the EC bypasses the fan curve while this bit is set, which is why
     * the tach counts drop to ~70 (≈6500 rpm) with the duty registers unchanged.
     * msi-ec and every MSI register map put the flag at 0x98 bit 7 (off = 0x02 on this
     * EC, so bit 0 is an unrelated flag); the whole byte is also reported below so a
     * fresh reading can be checked without rebuilding. */
    int bstRaw = -1;
    readByte(dev, set == 'A' ? "CBST" : "MFBT", bstRaw);
    int boost = bstRaw < 0 ? -1 : ((bstRaw >> 7) & 1);
    gBoost = boost;

    char blk[96];
    size_t pos = 0;
    for (unsigned int i = 0; i < 16; i++) {
        char m[8];
        int v = -1;
        if (set == 'A') snprintf(m, sizeof m, "BL%02X", i);
        else            snprintf(m, sizeof m, "MFB%X", i);
        readByte(dev, m, v);
        gBlock[i] = v;
        if (pos + 4 < sizeof blk)
            pos += snprintf(blk + pos, sizeof blk - pos, "%02X ", v < 0 ? 0xFF : v);
    }
    snprintf(gBlockText, sizeof gBlockText, "%c C0: %s", set, blk);

    gTemp = temp;
    for (int i = 0; i < 4; i++) gFw[i] = fw[i];
    gDuty[0] = duty[0];
    gDuty[1] = duty[1];

    snprintf(gCtrlText, sizeof gCtrlText, "dev=%s set=%c tempEC=%d fw=%c%c%c%c dutyCPU=%d dutyGPU=%d boost=%d bst=0x%02X",
             set == 'A' ? "ECFN" : "EC",
             set,
             temp,
             fw[0] >= 32 && fw[0] < 127 ? (char)fw[0] : '?',
             fw[1] >= 32 && fw[1] < 127 ? (char)fw[1] : '?',
             fw[2] >= 32 && fw[2] < 127 ? (char)fw[2] : '?',
             fw[3] >= 32 && fw[3] < 127 ? (char)fw[3] : '?',
             duty[0], duty[1], boost, bstRaw < 0 ? 0xFF : bstRaw);

    if (announce) {
        MSIFAN_LOG("controls: %s", gCtrlText);
        MSIFAN_LOG("block : %s", gBlockText);
    }

    /* Tach counts: BE16 pairs at 0xC8/0xC9 (CPU fan, F0Ac) and 0xCA/0xCB (GPU fan,
     * F1Ac) — read as a pair because the count needs more than one byte below
     * ~1880 rpm. A 16-bit read that lands outside the plausible range is retried as
     * the low byte alone so a stale high byte cannot fake a reading. */
    static const int hiIdx[2] = {0x08, 0x0A};
    static const int loIdx[2] = {0x09, 0x0B};
    int reported = 0;
    for (unsigned int i = 0; i < 2; i++) {
        int lo = gBlock[loIdx[i]], hi = gBlock[hiIdx[i]];
        int raw = 0, rpm = 0;
        if (lo >= 0 && hi >= 0) {
            int cand16 = (hi << 8) | lo;
            int r16 = 0, r8 = 0;
            if (cand16 > 0 && cand16 < (int)kMsiTachNumerator)
                r16 = (int)(kMsiTachNumerator / (UInt32)cand16);
            if (lo > 0)
                r8 = (int)(kMsiTachNumerator / (UInt32)lo);
            if (r16 >= kMsiTachMinRpm && r16 <= (int)kMsiTachMaxRpm) {
                raw = cand16; rpm = r16;
            } else if (r8 >= kMsiTachMinRpm && r8 <= (int)kMsiTachMaxRpm) {
                raw = lo; rpm = r8;
            }
        }
        gRaw[i] = raw;
        if (rpm != gRpm[i])
            MSIFAN_LOG("fan %u: raw %d -> %d rpm", i, raw, rpm);
        gRpm[i] = rpm;
        if (rpm > 0) reported++;
    }
    gFanCount = reported;
    return true;
}

void MSIFanSMC::registerSysctls()
{
    if (fSysctls) return;
    sysctl_register_oid(&sysctl__kern_msifanrpm0);
    sysctl_register_oid(&sysctl__kern_msifanrpm1);
    sysctl_register_oid(&sysctl__kern_msifanraw0);
    sysctl_register_oid(&sysctl__kern_msifanraw1);
    sysctl_register_oid(&sysctl__kern_msifanec);
    sysctl_register_oid(&sysctl__kern_msifanboost);
    sysctl_register_oid(&sysctl__kern_msifanctrl);
    sysctl_register_oid(&sysctl__kern_msifanblk);
    fSysctls = true;
}

void MSIFanSMC::tick()
{
    if (!fDevFN && !fDevEC && !findDevices()) {
        if (!fMissingLogged) {
            fMissingLogged = true;
            MSIFAN_LOG("no EC/ECFN ACPI device (is SSDT-MSI-FAN.aml loaded?)");
        }
        return;
    }
    registerSysctls();

    if (fGoodSet == 0) {
        if (probeSet('A', true)) {
            fGoodSet = 'A';
        } else if (probeSet('B', true)) {
            fGoodSet = 'B';
        } else {
            if (fLastFail != 'X') {
                fLastFail = 'X';
                MSIFAN_LOG("no usable EC method set (A: ECFN, B: EC-scope)");
            }
            return;
        }
    } else {
        probeSet(fGoodSet, false);
        fLastFail = 0;
    }

    fTicks++;
}

void MSIFanSMC::onTimer(OSObject *owner, IOTimerEventSource *src)
{
    auto *me = static_cast<MSIFanSMC *>(owner);
    if (me) me->tick();
    if (src) src->setTimeoutMS(2000);
}

bool MSIFanSMC::vsmcNotificationHandler(void *self, void *refCon, IOService *vsmc, IONotifier *notifier)
{
    if (!self || !vsmc) return false;
    auto *me = static_cast<MSIFanSMC *>(self);
    IOReturn ret = vsmc->callPlatformFunction(VirtualSMCAPI::SubmitPlugin, true, me, &me->vsmcPlugin, nullptr, nullptr);
    if (ret == kIOReturnSuccess) {
        me->setProperty("SMCSubmitted", kOSBooleanTrue);
        MSIFAN_LOG("plugin submitted to VirtualSMC");
        return true;
    }
    MSIFAN_LOG("SubmitPlugin failed: 0x%x", ret);
    return false;
}

bool MSIFanSMC::start(IOService *provider)
{
    if (!IOService::start(provider))
        return false;

    /* No ACPI access here: at this point IOACPIFamily and AppleACPIEC may still be
     * publishing, and touching IOACPIPlatformDevice this early faulted the kernel.
     * The timer below does the first device lookup a few seconds into boot instead. */
    for (unsigned int i = 0; i < 16; i++) gBlock[i] = -1;

    setProperty("MSIFanSMCalive", kOSBooleanTrue);

    UInt8 num = 2;
    VirtualSMCAPI::addKey(SMC_MAKE_IDENTIFIER('F','N','u','m'), vsmcPlugin.data,
                          VirtualSMCAPI::valueWithData(reinterpret_cast<const SMC_DATA *>(&num), sizeof num,
                                                       SmcKeyTypeUint8, new FanNumValue()));

    for (unsigned int fan = 0; fan < 2; fan++) {
        const char ac[4] = { 'F', (char)('0' + fan), 'A', 'c' };
        const char mn[4] = { 'F', (char)('0' + fan), 'M', 'n' };
        const char mx[4] = { 'F', (char)('0' + fan), 'M', 'x' };
        const char id[4] = { 'F', (char)('0' + fan), 'I', 'D' };

        VirtualSMCAPI::addKey(SMC_MAKE_IDENTIFIER(ac[0], ac[1], ac[2], ac[3]), vsmcPlugin.data,
                              VirtualSMCAPI::valueWithFp(0, SmcKeyTypeFpe2, new FanRpmValue(fan)));
        VirtualSMCAPI::addKey(SMC_MAKE_IDENTIFIER(mn[0], mn[1], mn[2], mn[3]), vsmcPlugin.data,
                              VirtualSMCAPI::valueWithFp(0, SmcKeyTypeFpe2));
        VirtualSMCAPI::addKey(SMC_MAKE_IDENTIFIER(mx[0], mx[1], mx[2], mx[3]), vsmcPlugin.data,
                              VirtualSMCAPI::valueWithFp(6000, SmcKeyTypeFpe2));

        char label[32];
        memset(label, ' ', sizeof label);
        /* fan 0 reads the 0xC8 pair (CPU), fan 1 the 0xCA pair (GPU) — MSI's layout. */
        const char *text = fan == 0 ? "CPU Fan" : "GPU Fan";
        memcpy(label, text, strlen(text));
        VirtualSMCAPI::addKey(SMC_MAKE_IDENTIFIER(id[0], id[1], id[2], id[3]), vsmcPlugin.data,
                              VirtualSMCAPI::valueWithData(reinterpret_cast<const SMC_DATA *>(label),
                                                           sizeof label, SmcKeyTypeCh8s,
                                                           new FanTextValue(text)));
    }

    qsort(const_cast<VirtualSMCKeyValue *>(vsmcPlugin.data.data()), vsmcPlugin.data.size(),
          sizeof(VirtualSMCKeyValue), VirtualSMCKeyValue::compare);
    vsmcNotifier = VirtualSMCAPI::registerHandler(vsmcNotificationHandler, this);
    setProperty("SMCKeys", (unsigned long long)vsmcPlugin.data.size(), 32);

    fWorkloop = IOWorkLoop::workLoop();
    if (!fWorkloop) return false;
    fTimer = IOTimerEventSource::timerEventSource(this, &MSIFanSMC::onTimer);
    if (!fTimer || fWorkloop->addEventSource(fTimer) != kIOReturnSuccess) return false;
    /* First fire late enough that the EC device tree is fully published. */
    fTimer->setTimeoutMS(4000);

    return vsmcNotifier != nullptr;
}

/* The kernel refuses a kext without _kmod_info: KMOD_EXPLICIT_DECL emits it (see SMCNvidiaGPU). */
#include <mach/kmod.h>
extern "C" kern_return_t _start(kmod_info_t *ki, void *d);
extern "C" kern_return_t _stop(kmod_info_t *ki, void *d);
extern "C" { KMOD_EXPLICIT_DECL(org.hackintosh.MSIFanSMC, "1.0.0", _start, _stop) }
extern "C" kern_return_t _start(kmod_info_t *ki, void *d) { return KERN_SUCCESS; }
extern "C" kern_return_t _stop(kmod_info_t *ki, void *d) { return KERN_SUCCESS; }

void MSIFanSMC::stop(IOService *provider)
{
    if (fSysctls) {
        sysctl_unregister_oid(&sysctl__kern_msifanrpm0);
        sysctl_unregister_oid(&sysctl__kern_msifanrpm1);
        sysctl_unregister_oid(&sysctl__kern_msifanraw0);
        sysctl_unregister_oid(&sysctl__kern_msifanraw1);
        sysctl_unregister_oid(&sysctl__kern_msifanec);
        sysctl_unregister_oid(&sysctl__kern_msifanboost);
        sysctl_unregister_oid(&sysctl__kern_msifanctrl);
        sysctl_unregister_oid(&sysctl__kern_msifanblk);
        fSysctls = false;
    }
    if (fTimer) {
        fTimer->cancelTimeout();
        if (fWorkloop) fWorkloop->removeEventSource(fTimer);
        fTimer->release();
        fTimer = nullptr;
    }
    if (fWorkloop) {
        fWorkloop->release();
        fWorkloop = nullptr;
    }
    if (vsmcNotifier) {
        vsmcNotifier->remove();
        vsmcNotifier = nullptr;
    }
    if (fDevFN) {
        fDevFN->release();
        fDevFN = nullptr;
    }
    if (fDevEC) {
        fDevEC->release();
        fDevEC = nullptr;
    }
    IOService::stop(provider);
}

/* free() is where SMCNvidiaGPU releases the OSObject; keep parity so unload is clean. */
void MSIFanSMC::free()
{
    if (fTimer) { fTimer->release(); fTimer = nullptr; }
    if (fDevFN) { fDevFN->release(); fDevFN = nullptr; }
    if (fDevEC) { fDevEC->release(); fDevEC = nullptr; }
    IOService::free();
}
