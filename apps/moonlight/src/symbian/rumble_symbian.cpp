// Rumble through the HWRM vibra API (CHWRMVibra). Vibration runs in short
// slices that are renewed while the game keeps rumbling, so a dropped
// connection can never leave the motor on.
#include "rumble.h"

#include <QSettings>
#include <hwrmvibra.h>

namespace {
const int KSliceMs = 3000;
const int KRenewMs = 2500;
}

class RumblePrivate
{
public:
    RumblePrivate() : vibra(0) {}
    ~RumblePrivate() { delete vibra; }
    CHWRMVibra *vibra;
};

Rumble::Rumble(QObject *parent)
    : QObject(parent), d(new RumblePrivate), m_level(0), m_reported(false)
{
    m_enabled = QSettings().value("rumble/enabled", true).toBool();
    m_refresh.setInterval(KRenewMs);
    connect(&m_refresh, SIGNAL(timeout()), this, SLOT(refresh()));
}

Rumble::~Rumble()
{
    stop();
    delete d;
}

void Rumble::setEnabled(bool on)
{
    m_enabled = on;
    QSettings().setValue("rumble/enabled", on);
    if (!on)
        stop();
}

void Rumble::set(int lowFreq, int highFreq)
{
    int level = qMax(lowFreq, highFreq) * 100 / 65535;
    level = (level + 5) / 10 * 10;         // fewer motor restarts
    if (!m_enabled || level < 10) {
        stop();
        return;
    }
    if (level != m_level)
        start(level);
}

void Rumble::start(int intensity)
{
    if (!d->vibra) {
        TRAPD(err, d->vibra = CHWRMVibra::NewL());
        if (err != KErrNone) {
            if (!m_reported)
                emit log(QString("rumble: no vibra (%1)").arg(err));
            m_reported = true;
            return;
        }
    }
    TRAPD(err, d->vibra->StartVibraL(KSliceMs, intensity));
    if (err != KErrNone) {
        // KErrAccessDenied: vibration is switched off in the phone's profile.
        if (!m_reported)
            emit log(QString("rumble: StartVibraL failed (%1)%2").arg(err)
                         .arg(err == KErrAccessDenied ? ", vibration is off in the profile" : ""));
        m_reported = true;
        return;
    }
    m_level = intensity;
    m_refresh.start();
}

void Rumble::refresh()
{
    if (m_level > 0)
        start(m_level);
}

void Rumble::stop()
{
    m_refresh.stop();
    if (m_level > 0 && d->vibra) {
        TRAP_IGNORE(d->vibra->StopVibraL());
    }
    m_level = 0;
}
