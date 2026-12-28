#ifndef TORCH_H
#define TORCH_H

#include <QObject>
#include <QString>

// The rear LED on Symbian, with simulated state elsewhere.
class TorchBackend;

class Torch : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool on READ isOn WRITE setOn NOTIFY onChanged)
    Q_PROPERTY(bool failed READ hasFailed NOTIFY failedChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
public:
    explicit Torch(QObject *parent = 0);
    ~Torch();

    bool isOn() const { return m_on; }
    bool hasFailed() const { return m_failed; }
    QString status() const { return m_status; }
    void setOn(bool on);

    // Called by the backend.
    void backendLit(bool lit);
    void backendFailed(const QString &why);

public slots:
    void toggle() { setOn(!(m_starting || m_on)); }

signals:
    void onChanged();
    void failedChanged();
    void statusChanged();

private:
    void setStatus(const QString &s);
    void setFailed(bool failed);
    TorchBackend *m_backend;
    bool m_on;
    bool m_starting;
    bool m_failed;
    QString m_status;
};

// One per platform: torch_symbian.cpp / torch_stub.cpp.
class TorchBackend
{
public:
    static TorchBackend *create(Torch *owner);
    virtual ~TorchBackend() {}
    virtual void switchOn() = 0;
    virtual void switchOff() = 0;
};

#endif
