#ifndef SESSION_H
#define SESSION_H

// One connection: SshClient + terminal emulator, exposed to QML.
#include <QObject>
#include <QStringList>
#include <QVariantList>
#include "vt.h"

class SshClient;
class Manager;

class Session : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString name READ name CONSTANT)
    Q_PROPERTY(QString host READ host CONSTANT)
    Q_PROPERTY(int port READ port CONSTANT)
    Q_PROPERTY(QString user READ user CONSTANT)
    Q_PROPERTY(QString label READ label NOTIFY labelChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)          // connecting auth ready stalled closed
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(QString cipher READ cipher NOTIFY statusChanged)
    Q_PROPERTY(QString stats READ stats NOTIFY statsChanged)            // ping, key echo, screen draw
    Q_PROPERTY(bool commandMode READ commandMode WRITE setCommandMode NOTIFY commandModeChanged)
    Q_PROPERTY(QString commandDraft READ commandDraft WRITE setCommandDraft NOTIFY commandDraftChanged)
    Q_PROPERTY(bool activity READ activity NOTIFY activityChanged)        // output while not looked at
    Q_PROPERTY(bool ctrlLatched READ ctrlLatched WRITE setCtrlLatched NOTIFY latchChanged)
    Q_PROPERTY(bool altLatched READ altLatched WRITE setAltLatched NOTIFY latchChanged)
    // Pending prompt shown on the pane: "" | "hostkey" | "password" | "prompts"
    Q_PROPERTY(QString prompt READ prompt NOTIFY promptChanged)
    Q_PROPERTY(QVariantMap promptInfo READ promptInfo NOTIFY promptChanged)

public:
    Session(Manager *mgr, const QVariantMap &host, QObject *parent = 0);
    ~Session();

    QString name() const { return m_name; }
    QString host() const { return m_host; }
    int port() const { return m_port; }
    QString user() const { return m_user; }
    QString label() const;
    QString status() const { return m_status; }
    QString statusText() const { return m_statusText; }
    QString cipher() const;
    QString stats() const;
    void reportDraw(int ms) { m_drawMs = ms; }
    bool commandMode() const { return m_commandMode; }
    void setCommandMode(bool enabled);
    QString commandDraft() const { return m_commandDraft; }
    void setCommandDraft(const QString &draft);
    bool activity() const { return m_activity; }
    void setActivity(bool a) { if (a != m_activity) { m_activity = a; emit activityChanged(); } }
    bool ctrlLatched() const { return m_ctrl; }
    bool altLatched() const { return m_alt; }
    void setCtrlLatched(bool b) { if (b != m_ctrl) { m_ctrl = b; emit latchChanged(); } }
    void setAltLatched(bool b) { if (b != m_alt) { m_alt = b; emit latchChanged(); } }
    QString prompt() const { return m_prompt; }
    QVariantMap promptInfo() const { return m_promptInfo; }

    Vt *vt() { return &m_vt; }
    bool visibleOnScreen() const { return m_shown > 0; }
    void addViewer(int d) { m_shown += d; if (m_shown > 0) setActivity(false); }

    // From the terminal view: its size in cells (sent to the server).
    void setTermSize(int cols, int rows);
    // A key from the hardware keyboard (or toolbar), as Qt key + modifiers + text.
    void key(int qtKey, int modifiers, const QString &text);

    Q_INVOKABLE void start();
    Q_INVOKABLE void reconnect();
    Q_INVOKABLE void close();
    Q_INVOKABLE void sendText(const QString &text);      // typed text (soft keyboard)
    Q_INVOKABLE void sendKey(const QString &name);       // toolbar: esc tab up down left right home end pgup pgdn
    Q_INVOKABLE bool submitCommand();
    Q_INVOKABLE void paste();
    Q_INVOKABLE void scrollBy(int lines);
    Q_INVOKABLE void acceptHostKey(bool accept);
    Q_INVOKABLE void answerPassword(const QString &pw, bool remember);
    Q_INVOKABLE void answerPrompts(const QStringList &answers);
    Q_INVOKABLE void cancelPrompt();

signals:
    void labelChanged();
    void statusChanged();
    void statsChanged();
    void activityChanged();
    void commandModeChanged();
    void commandDraftChanged();
    void latchChanged();
    void promptChanged();
    void screenChanged();
    void bell();

private slots:
    void onState(int state);
    void onLinkStalled(bool stalled);
    void onHostKey(const QString &type, const QString &fp, const QByteArray &blob);
    void onPassword(const QString &prompt, bool retry);
    void onPrompts(const QString &title, const QString &instruction, const QStringList &prompts, const QList<bool> &echo);
    void onBanner(const QString &text);
    void onData(const QByteArray &data);
    void onClosed(const QString &reason, int exitStatus);

private:
    void send(const QByteArray &bytes);
    void note(const QString &text, int color = 6);       // a coloured status line in the terminal
    void setStatus(const QString &s, const QString &text);
    void setPrompt(const QString &p, const QVariantMap &info = QVariantMap());
    void feed(const QByteArray &d);

    Manager *m_mgr;
    SshClient *m_ssh;
    Vt m_vt;
    QString m_name, m_host, m_user, m_password;
    int m_port;
    bool m_useKey;
    QString m_status, m_statusText;
    QString m_commandDraft;
    bool m_commandMode;
    bool m_activity, m_ctrl, m_alt;
    int m_shown;
    int m_drawMs;
    int m_cols, m_rows;
    QString m_prompt;
    QVariantMap m_promptInfo;
    QByteArray m_pendingKey;
    QString m_pendingKeyType;
};

#endif
