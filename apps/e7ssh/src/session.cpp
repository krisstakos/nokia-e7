#include "session.h"
#include "sshclient.h"
#include "manager.h"
#include <QApplication>
#include <QClipboard>

Session::Session(Manager *mgr, const QVariantMap &h, QObject *parent)
    : QObject(parent), m_mgr(mgr), m_ssh(0), m_vt(80, 24), m_commandMode(true), m_activity(false), m_ctrl(false), m_alt(false),
      m_shown(0), m_drawMs(-1), m_cols(80), m_rows(24)
{
    m_name = h.value("name").toString();
    m_host = h.value("host").toString().trimmed();
    m_port = h.value("port", 22).toInt();
    if (m_port <= 0) m_port = 22;
    m_user = h.value("user").toString().trimmed();
    m_password = h.value("password").toString();
    m_useKey = h.value("useKey", true).toBool();
    if (m_name.isEmpty()) m_name = m_host;
    m_status = "closed";
}

Session::~Session()
{
    if (m_ssh) m_ssh->disconnect(this);
}

QString Session::label() const
{
    QString t = m_vt.title().trimmed();
    if (!t.isEmpty()) return t;
    return m_user.isEmpty() ? m_host : m_user + "@" + m_name;
}

QString Session::cipher() const { return m_ssh ? m_ssh->cipherInfo() : QString(); }

QString Session::stats() const
{
    if (!m_ssh) return QString();
    struct F { static QString ms(int v) { return v < 0 ? QString::fromUtf8("–") : QString::number(v); } };
    return "ping " + F::ms(m_ssh->pingMs()) + QString::fromUtf8(" · echo ") + F::ms(m_ssh->echoMs())
        + QString::fromUtf8(" · draw ") + F::ms(m_drawMs) + " ms";
}

void Session::setStatus(const QString &s, const QString &text)
{
    m_status = s;
    m_statusText = text;
    emit statusChanged();
}

void Session::setPrompt(const QString &p, const QVariantMap &info)
{
    m_prompt = p;
    m_promptInfo = info;
    emit promptChanged();
}

void Session::feed(const QByteArray &d)
{
    m_vt.feed(d);
    QByteArray r = m_vt.takeReplies();
    if (!r.isEmpty() && m_ssh) m_ssh->write(r);
    if (m_vt.takeTitleChanged()) emit labelChanged();
    if (m_vt.takeBell()) emit bell();
    if (!m_shown) setActivity(true);
    emit screenChanged();
}

void Session::note(const QString &text, int color)
{
    QByteArray d = "\x1b[0m\r\n\x1b[38;5;" + QByteArray::number(color) + "m" + text.toUtf8() + "\x1b[0m\r\n";
    m_vt.feed(d);
    emit screenChanged();
}

// ---------------------------------------------------------------- connection

void Session::start()
{
    if (m_ssh) { m_ssh->disconnect(this); m_ssh->deleteLater(); }
    m_ssh = new SshClient(this);
    connect(m_ssh, SIGNAL(stateChanged(int)), this, SLOT(onState(int)));
    connect(m_ssh, SIGNAL(linkStalled(bool)), this, SLOT(onLinkStalled(bool)));
    connect(m_ssh, SIGNAL(statsChanged()), this, SIGNAL(statsChanged()));
    connect(m_ssh, SIGNAL(hostKeyReceived(QString,QString,QByteArray)), this, SLOT(onHostKey(QString,QString,QByteArray)));
    connect(m_ssh, SIGNAL(passwordNeeded(QString,bool)), this, SLOT(onPassword(QString,bool)));
    connect(m_ssh, SIGNAL(promptsNeeded(QString,QString,QStringList,QList<bool>)),
            this, SLOT(onPrompts(QString,QString,QStringList,QList<bool>)));
    connect(m_ssh, SIGNAL(bannerReceived(QString)), this, SLOT(onBanner(QString)));
    connect(m_ssh, SIGNAL(dataReceived(QByteArray)), this, SLOT(onData(QByteArray)));
    connect(m_ssh, SIGNAL(closed(QString,int)), this, SLOT(onClosed(QString,int)));
    if (m_useKey) m_ssh->setIdentity(m_mgr->identity());
    m_ssh->setPassword(m_password);
    note(QString::fromUtf8("Connecting to %1@%2:%3 …").arg(m_user, m_host).arg(m_port), 245);
    setStatus("connecting", "Connecting");
    m_ssh->connectToHost(m_host, m_port, m_user, m_cols, m_rows);
}

void Session::reconnect()
{
    setPrompt("");
    start();
}

void Session::close()
{
    if (m_ssh && m_ssh->state() != SshClient::Closed) m_ssh->disconnectFromHost();
}

void Session::onState(int s)
{
    switch (s) {
    case SshClient::Network: setStatus("connecting", "Starting network"); break;
    case SshClient::Connecting: setStatus("connecting", "Connecting"); break;
    case SshClient::KeyExchange: setStatus("connecting", "Securing"); break;
    case SshClient::HostKeyWait: setStatus("auth", "Verify host"); break;
    case SshClient::Authenticating: setStatus("auth", "Signing in"); break;
    case SshClient::Opening: setStatus("auth", "Opening shell"); break;
    case SshClient::Ready:
        note(m_ssh->timingInfo(), 245);
        setPrompt("");
        setStatus("ready", "Connected");
        m_ssh->resize(m_cols, m_rows);
        break;
    default: break;
    }
}

void Session::onLinkStalled(bool stalled)
{
    if (stalled) setStatus("stalled", "Connection slow");
    else setStatus("ready", "Connected");
}

void Session::onHostKey(const QString &type, const QString &fp, const QByteArray &blob)
{
    QString known = m_mgr->knownHost(m_host, m_port);
    SshClient::log(QString("ui: host key %1, %2").arg(type, known == fp ? "known" : known.isEmpty() ? "new, asking" : "CHANGED, asking"));
    if (known == fp) { m_ssh->acceptHostKey(true); return; }
    m_pendingKey = blob;
    m_pendingKeyType = type;
    QVariantMap info;
    info["type"] = type;
    info["fingerprint"] = fp;
    info["changed"] = !known.isEmpty();
    info["host"] = m_host + (m_port != 22 ? ":" + QString::number(m_port) : QString());
    setPrompt("hostkey", info);
}

void Session::acceptHostKey(bool accept)
{
    if (m_prompt != "hostkey" || !m_ssh) return;
    if (accept) m_mgr->rememberHost(m_host, m_port, SshClient::fingerprint(m_pendingKey));
    setPrompt("");
    m_ssh->acceptHostKey(accept);
}

void Session::onPassword(const QString &prompt, bool retry)
{
    SshClient::log(QString("ui: password prompt%1").arg(retry ? " (retry)" : ""));
    QVariantMap info;
    info["text"] = prompt;
    info["retry"] = retry;
    setPrompt("password", info);
}

void Session::answerPassword(const QString &pw, bool remember)
{
    if (!m_ssh) return;
    if (m_prompt == "prompts") { answerPrompts(QStringList() << pw); return; }
    setPrompt("");
    if (remember) { m_password = pw; m_mgr->savePassword(m_name, m_host, m_user, pw); }
    m_ssh->sendPassword(pw);
}

void Session::onPrompts(const QString &title, const QString &instruction, const QStringList &prompts, const QList<bool> &echo)
{
    SshClient::log(QString("ui: %1 login prompt(s)").arg(prompts.size()));
    QVariantMap info;
    info["title"] = title;
    info["instruction"] = instruction;
    info["prompts"] = prompts;
    QVariantList e;
    foreach (bool b, echo) e << b;
    info["echo"] = e;
    info["text"] = prompts.value(0);
    setPrompt("prompts", info);
}

void Session::answerPrompts(const QStringList &answers)
{
    if (!m_ssh) return;
    setPrompt("");
    m_ssh->sendResponses(answers);
}

void Session::cancelPrompt()
{
    setPrompt("");
    if (m_ssh) m_ssh->disconnectFromHost();
}

void Session::onBanner(const QString &text)
{
    QString t = text;
    t.replace("\r\n", "\n").replace("\n", "\r\n");
    feed(t.toUtf8());
}

void Session::onData(const QByteArray &data) { feed(data); }

void Session::onClosed(const QString &reason, int exitStatus)
{
    Q_UNUSED(exitStatus);
    setPrompt("");
    setStatus("closed", reason);
    note(reason + QString::fromUtf8(" · press Enter to reconnect"), reason.startsWith("Session ended") ? 245 : 203);
}

// ---------------------------------------------------------------- input

void Session::setTermSize(int cols, int rows)
{
    if (cols < 2 || rows < 2 || (cols == m_cols && rows == m_rows)) return;
    m_cols = cols; m_rows = rows;
    m_vt.resize(cols, rows);
    if (m_ssh) m_ssh->resize(cols, rows);
    emit screenChanged();
}

void Session::send(const QByteArray &bytes)
{
    if (m_vt.scrollOffset()) { m_vt.setScrollOffset(0); emit screenChanged(); }
    if (m_ssh && m_ssh->state() != SshClient::Closed) m_ssh->write(bytes);
}

void Session::key(int k, int mods, const QString &text)
{
    bool ctrl = (mods & Qt::ControlModifier) || m_ctrl;
    bool alt = (mods & Qt::AltModifier) || m_alt;
    bool shift = mods & Qt::ShiftModifier;
    setCtrlLatched(false);
    setAltLatched(false);

    if (m_status == "closed") {
        if (k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Select) reconnect();
        return;
    }
    // Shift+PgUp/PgDn (and Shift+Up/Down): scroll back through history.
    if (shift && !ctrl && (k == Qt::Key_PageUp || k == Qt::Key_PageDown || k == Qt::Key_Up || k == Qt::Key_Down)) {
        int page = qMax(1, m_rows - 2);
        int d = k == Qt::Key_PageUp ? page : k == Qt::Key_PageDown ? -page : k == Qt::Key_Up ? 1 : -1;
        scrollBy(d);
        return;
    }

    bool app = m_vt.appCursorKeys();
    int m = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);
    QByteArray mod = m > 1 ? "1;" + QByteArray::number(m) : QByteArray();
    QByteArray out;
    const char *arrow = 0;
    switch (k) {
    case Qt::Key_Up: arrow = "A"; break;
    case Qt::Key_Down: arrow = "B"; break;
    case Qt::Key_Right: arrow = "C"; break;
    case Qt::Key_Left: arrow = "D"; break;
    case Qt::Key_Home: arrow = "H"; break;
    case Qt::Key_End: arrow = "F"; break;
    default: break;
    }
    if (arrow) {
        if (m > 1) out = "\x1b[" + mod + arrow;
        else out = QByteArray(app ? "\x1bO" : "\x1b[") + arrow;
        send(out);
        return;
    }
    switch (k) {
    case Qt::Key_PageUp: out = "\x1b[5~"; break;
    case Qt::Key_PageDown: out = "\x1b[6~"; break;
    case Qt::Key_Insert: out = "\x1b[2~"; break;
    case Qt::Key_Delete: out = "\x1b[3~"; break;
    case Qt::Key_Backspace: out = ctrl ? "\x08" : "\x7f"; break;
    case Qt::Key_Return: case Qt::Key_Enter: case Qt::Key_Select: out = "\r"; break;
    case Qt::Key_Tab: out = "\t"; break;
    case Qt::Key_Backtab: out = "\x1b[Z"; break;
    case Qt::Key_Escape: out = "\x1b"; break;
    case Qt::Key_F1: out = "\x1bOP"; break;
    case Qt::Key_F2: out = "\x1bOQ"; break;
    case Qt::Key_F3: out = "\x1bOR"; break;
    case Qt::Key_F4: out = "\x1bOS"; break;
    case Qt::Key_F5: out = "\x1b[15~"; break;
    case Qt::Key_F6: out = "\x1b[17~"; break;
    case Qt::Key_F7: out = "\x1b[18~"; break;
    case Qt::Key_F8: out = "\x1b[19~"; break;
    case Qt::Key_F9: out = "\x1b[20~"; break;
    case Qt::Key_F10: out = "\x1b[21~"; break;
    case Qt::Key_F11: out = "\x1b[23~"; break;
    case Qt::Key_F12: out = "\x1b[24~"; break;
    default:
        if (ctrl) {
            int c = -1;
            if (k >= Qt::Key_A && k <= Qt::Key_Z) c = k - Qt::Key_A + 1;
            else if (k == Qt::Key_Space || k == Qt::Key_At || k == Qt::Key_2) c = 0;
            else if (k == Qt::Key_BracketLeft || k == Qt::Key_3) c = 27;
            else if (k == Qt::Key_Backslash || k == Qt::Key_4) c = 28;
            else if (k == Qt::Key_BracketRight || k == Qt::Key_5) c = 29;
            else if (k == Qt::Key_AsciiCircum || k == Qt::Key_6) c = 30;
            else if (k == Qt::Key_Underscore || k == Qt::Key_Minus || k == Qt::Key_7) c = 31;
            else if (k == Qt::Key_Question || k == Qt::Key_8) c = 127;
            else if (!text.isEmpty()) {
                ushort u = text.at(0).toUpper().unicode();
                if (u >= '@' && u <= '_') c = u - '@';
                else if (u < 32) c = u;
            }
            if (c >= 0) out = QByteArray(1, char(c));
        }
        if (out.isEmpty() && !text.isEmpty()) {
            QString t = text;
            if (t.at(0).unicode() == 0x2029 || t.at(0).unicode() == '\n') t = "\r";   // paragraph separator from FEPs
            out = t.toUtf8();
        }
    }
    if (out.isEmpty()) return;
    if (alt) out.prepend('\x1b');
    send(out);
}

void Session::sendText(const QString &text)
{
    if (text.isEmpty()) return;
    if (m_ctrl || m_alt) {
        foreach (QChar c, text) key(0, 0, QString(c));
        return;
    }
    if (m_status == "closed") { if (text.contains('\n') || text.contains('\r')) reconnect(); return; }
    QString t = text;
    t.replace('\n', '\r');
    send(t.toUtf8());
}

void Session::sendKey(const QString &n)
{
    static const struct { const char *name; int key; } map[] = {
        { "esc", Qt::Key_Escape }, { "tab", Qt::Key_Tab }, { "up", Qt::Key_Up }, { "down", Qt::Key_Down },
        { "left", Qt::Key_Left }, { "right", Qt::Key_Right }, { "home", Qt::Key_Home }, { "end", Qt::Key_End },
        { "pgup", Qt::Key_PageUp }, { "pgdn", Qt::Key_PageDown }, { "enter", Qt::Key_Return },
        { "bksp", Qt::Key_Backspace }, { "del", Qt::Key_Delete }, { 0, 0 }
    };
    for (int i = 0; map[i].name; i++)
        if (n == map[i].name) { key(map[i].key, 0, QString()); return; }
    key(0, 0, n);           // a literal character: | ~ / -
}

void Session::setCommandMode(bool enabled)
{
    if (m_commandMode == enabled) return;
    m_commandMode = enabled;
    setCtrlLatched(false);
    setAltLatched(false);
    emit commandModeChanged();
}

void Session::setCommandDraft(const QString &draft)
{
    if (m_commandDraft == draft) return;
    m_commandDraft = draft;
    emit commandDraftChanged();
}

bool Session::submitCommand()
{
    if (!m_commandMode || m_status != "ready" || !m_ssh) return false;
    QString command = m_commandDraft;
    command.replace("\r\n", " ").replace('\r', ' ').replace('\n', ' ');
    command.replace(QChar(0x2028), QChar(' ')).replace(QChar(0x2029), QChar(' '));
    if (!m_ssh->write(command.toUtf8() + '\r', true)) return false;
    if (m_vt.scrollOffset()) {
        m_vt.setScrollOffset(0);
        emit screenChanged();
    }
    setCommandDraft(QString());
    return true;
}

void Session::paste()
{
    QString t = QApplication::clipboard()->text();
    if (t.isEmpty()) return;
    if (m_commandMode) {
        setCommandDraft(m_commandDraft + t);
        return;
    }
    t.replace("\r\n", "\r").replace('\n', '\r');
    QByteArray d = t.toUtf8();
    if (m_vt.bracketedPaste()) d = "\x1b[200~" + d + "\x1b[201~";
    send(d);
}

void Session::scrollBy(int lines)
{
    m_vt.setScrollOffset(m_vt.scrollOffset() + lines);
    emit screenChanged();
}
