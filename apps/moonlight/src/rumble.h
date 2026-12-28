// Game rumble on the phone's vibration motor. Xbox pads have two motors; the
// phone has one, so the stronger of the two sets the intensity.
#ifndef RUMBLE_H
#define RUMBLE_H

#include <QObject>
#include <QTimer>

class RumblePrivate;

class Rumble : public QObject
{
    Q_OBJECT
public:
    explicit Rumble(QObject *parent = 0);
    ~Rumble();
    bool enabled() const { return m_enabled; }
    void setEnabled(bool on);

public slots:
    void set(int lowFreq, int highFreq);   // 0..65535 each, as sent by the PC
    void stop();

signals:
    void log(const QString &line);

private slots:
    void refresh();

private:
    void start(int intensity);
    RumblePrivate *d;
    bool m_enabled;
    int m_level;          // percent, 0 = off
    bool m_reported;      // a failure was logged once
    QTimer m_refresh;
};

#endif
