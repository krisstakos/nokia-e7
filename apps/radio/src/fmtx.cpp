#include "fmtx.h"
#include <QTimer>

FmTx::FmTx(QObject *parent)
    : QObject(parent), m_backend(0), m_state(Off), m_freq(88100), m_min(88100), m_max(107900), m_step(100),
      m_busy(false)
{
    m_backend = FmTxBackend::create(this);
}

FmTx::~FmTx() { delete m_backend; }

bool FmTx::available() const { return m_backend && m_backend->available(); }

QString FmTx::status() const
{
    if (m_busy) return "Switching on…";
    switch (m_state) {
    case Active: return "Broadcasting";
    case Inactive: return "On air when music plays";
    case Scanning: return "Looking for a clear frequency…";
    case PowerSaveInactivity: return "Paused: nothing playing for a while";
    case PowerSaveAccessory: return "Paused: headset or TV-out connected";
    case Off: return "Off";
    default: return "";
    }
}

void FmTx::enable(int khz)
{
    if (!available()) { m_error = "This phone has no FM transmitter"; emit changed(); return; }
    m_error.clear();
    m_busy = true;
    emit changed();
    m_backend->enable(qBound(m_min, khz, m_max));
}

void FmTx::disable() { if (m_backend) m_backend->disable(); }

void FmTx::setFrequency(int khz)
{
    khz = qBound(m_min, khz, m_max);
    if (m_step > 0) khz = m_min + (khz - m_min + m_step / 2) / m_step * m_step;
    m_freq = khz;
    emit changed();
    if (enabled() && m_backend) m_backend->setFrequency(khz);
}

void FmTx::findClear() { if (m_backend && enabled()) m_backend->findClear(); }

void FmTx::setRadioText(const QString &text)
{
    if (text == m_rt) return;
    m_rt = text;
    emit changed();
    if (m_backend && enabled()) m_backend->setRadioText(text);
}

void FmTx::reportState(int state)
{
    bool wasOn = enabled();
    m_state = state;
    if (state != Unknown) m_busy = false;
    if (!wasOn && enabled() && m_backend && !m_rt.isEmpty()) m_backend->setRadioText(m_rt);
    emit changed();
}
void FmTx::reportFrequency(int khz) { m_freq = khz; emit changed(); }
void FmTx::reportRange(int min, int max, int step) { m_min = min; m_max = max; m_step = step; emit changed(); }
void FmTx::reportError(const QString &error) { m_error = error; m_busy = false; emit changed(); }
void FmTx::reportBusy(bool busy) { m_busy = busy; emit changed(); }

#ifndef Q_OS_SYMBIAN
// ---- Simulator: pretends to be the E7's transmitter (88.1 - 107.9 MHz) -------------
namespace {
class FakeTx : public FmTxBackend
{
public:
    FakeTx(FmTx *t) : m_t(t), m_freq(88100) { m_t->reportRange(88100, 107900, 100); }
    bool available() const { return true; }
    void enable(int khz) { m_freq = khz; m_t->reportFrequency(khz); m_t->reportState(FmTx::Active); }
    void disable() { m_t->reportState(FmTx::Off); }
    void setFrequency(int khz) { m_freq = khz; m_t->reportFrequency(khz); }
    void findClear()
    {
        // Clear channels between the made-up stations of the fake receiver.
        static const int clear[] = { 87900, 90300, 92700, 96500, 99900, 104700, 107500 };
        int pick = clear[0];
        for (unsigned i = 0; i < sizeof(clear) / sizeof(clear[0]); i++)
            if (clear[i] > m_freq) { pick = clear[i]; break; }
        if (pick < 88100) pick = 88100;
        setFrequency(pick);
    }
    void setRadioText(const QString &) {}
private:
    FmTx *m_t;
    int m_freq;
};
}
FmTxBackend *FmTxBackend::create(FmTx *owner) { return new FakeTx(owner); }
#endif
