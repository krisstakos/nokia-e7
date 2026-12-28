#ifndef FMTX_H
#define FMTX_H

#include <QObject>

class FmTxBackend;

// The phone's FM transmitter: whatever the phone plays (here: the music
// player) is also broadcast on an FM frequency, so a car or home radio can
// play it. Frequencies are in kHz (the phone allows 88.1 - 107.9 MHz).
class FmTx : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool enabled READ enabled NOTIFY changed)          // switched on (active or idle)
    Q_PROPERTY(bool active READ active NOTIFY changed)            // actually transmitting audio
    Q_PROPERTY(bool busy READ busy NOTIFY changed)                // switching / scanning
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(int frequency READ frequency NOTIFY changed)
    Q_PROPERTY(int minFrequency READ minFrequency NOTIFY changed)
    Q_PROPERTY(int maxFrequency READ maxFrequency NOTIFY changed)
    Q_PROPERTY(int step READ step NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString radioText READ radioText NOTIFY changed)
public:
    enum State { Unknown = 0, Off = 1, Active = 2, Inactive = 4, PowerSaveInactivity = 8,
                 PowerSaveAccessory = 0x10, Scanning = 0x20 };
    explicit FmTx(QObject *parent = 0);
    ~FmTx();

    bool available() const;
    bool enabled() const { return m_state == Active || m_state == Inactive || m_state == Scanning; }
    bool active() const { return m_state == Active; }
    bool busy() const { return m_busy || m_state == Scanning; }
    QString status() const;
    int frequency() const { return m_freq; }
    int minFrequency() const { return m_min; }
    int maxFrequency() const { return m_max; }
    int step() const { return m_step; }
    QString error() const { return m_error; }
    QString radioText() const { return m_rt; }

    Q_INVOKABLE void enable(int khz);
    Q_INVOKABLE void disable();
    Q_INVOKABLE void setFrequency(int khz);
    Q_INVOKABLE void findClear();                 // jump to the quietest nearby frequency
    Q_INVOKABLE void setRadioText(const QString &text);

    // Called by the backend.
    void reportState(int state);
    void reportFrequency(int khz);
    void reportRange(int min, int max, int step);
    void reportError(const QString &error);
    void reportBusy(bool busy);

signals:
    void changed();

private:
    FmTxBackend *m_backend;
    int m_state, m_freq, m_min, m_max, m_step;
    bool m_busy;
    QString m_error, m_rt;
};

class FmTxBackend
{
public:
    virtual ~FmTxBackend() {}
    virtual bool available() const = 0;
    virtual void enable(int khz) = 0;
    virtual void disable() = 0;
    virtual void setFrequency(int khz) = 0;
    virtual void findClear() = 0;
    virtual void setRadioText(const QString &text) = 0;
    static FmTxBackend *create(FmTx *owner);
};

#endif
