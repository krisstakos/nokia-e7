#include "manager.h"
#include "e7brightness.h"
#include "session.h"
#include "sshclient.h"
#include "sshwire.h"
extern "C" {
#include "crypto/tweetnacl.h"
}

#include <QSettings>
#include <QKeyEvent>
#include <QApplication>
#include <QClipboard>
#include <QDeclarativeView>
#include <QGraphicsScene>
#include <QGraphicsObject>
#include <QFile>
#include <QDir>

static void brightnessLog(const char *line) { SshClient::log(QString::fromUtf8(line)); }

Manager::Manager(QObject *parent)
    : QObject(parent), m_view(0), m_focus(0), m_grid(false), m_page("home"), m_fontSingle(1), m_fontGrid(0), m_toolbar(true)
{
    QSettings s;
    m_hosts = s.value("hosts").toList();
    m_key = QByteArray::fromBase64(s.value("key").toByteArray());
    m_fontSingle = qBound(0, s.value("fontSingle", 1).toInt(), 2);
    m_fontGrid = qBound(0, s.value("fontGrid", 0).toInt(), 2);
    m_toolbar = s.value("toolbar", true).toBool();
    e7brightness_set_logger(brightnessLog);
    e7brightness_apply(s.value("brightness", E7BRIGHTNESS_DEFAULT).toInt());
    if (m_key.size() != 64) newKey();
    qApp->installEventFilter(this);
}

Manager::~Manager()
{
    foreach (Session *s, m_sessions) s->close();
}

// ---------------------------------------------------------------- properties

QVariantList Manager::sessions() const
{
    QVariantList l;
    foreach (Session *s, m_sessions) l << QVariant::fromValue(static_cast<QObject *>(s));
    return l;
}

QVariantList Manager::panes() const
{
    QVariantList l;
    for (int i = 0; i < 4; i++) l << QVariant::fromValue(static_cast<QObject *>(m_slots[i].data()));
    return l;
}

QObject *Manager::current() const { return focused(); }
Session *Manager::focused() const { return m_slots[m_focus].data(); }

void Manager::touchLayout() { emit layoutChanged(); }

void Manager::setFocusSlot(int s)
{
    s = qBound(0, s, 3);
    if (s == m_focus) return;
    m_focus = s;
    touchLayout();
}

void Manager::setGrid(bool g)
{
    if (g == m_grid) return;
    m_grid = g;
    if (!g && !focused()) {
        for (int i = 0; i < 4; i++) if (m_slots[i]) { m_focus = i; break; }
    }
    touchLayout();
}

void Manager::setPage(const QString &p)
{
    if (p == m_page) return;
    m_page = p;
    emit pageChanged();
}

void Manager::setFontSingle(int f) { f = qBound(0, f, 2); if (f != m_fontSingle) { m_fontSingle = f; QSettings().setValue("fontSingle", f); emit prefsChanged(); } }
void Manager::setFontGrid(int f) { f = qBound(0, f, 2); if (f != m_fontGrid) { m_fontGrid = f; QSettings().setValue("fontGrid", f); emit prefsChanged(); } }
void Manager::setToolbar(bool b) { if (b != m_toolbar) { m_toolbar = b; QSettings().setValue("toolbar", b); emit prefsChanged(); } }
int Manager::brightness() const { return e7brightness_level(); }
void Manager::setBrightness(int percent)
{
    if (percent == e7brightness_level()) return;
    e7brightness_apply(percent);
    QSettings().setValue("brightness", e7brightness_level());
    emit prefsChanged();
}

// ---------------------------------------------------------------- hosts

void Manager::persistHosts()
{
    QSettings().setValue("hosts", m_hosts);
    emit hostsChanged();
}

void Manager::saveHost(int index, const QVariantMap &h)
{
    QVariantMap m = h;
    if (m.value("name").toString().trimmed().isEmpty()) m["name"] = m.value("host");
    if (m.value("port").toInt() <= 0) m["port"] = 22;
    if (index >= 0 && index < m_hosts.size()) m_hosts[index] = m;
    else m_hosts.append(m);
    persistHosts();
}

void Manager::removeHost(int index)
{
    if (index < 0 || index >= m_hosts.size()) return;
    m_hosts.removeAt(index);
    persistHosts();
}

void Manager::savePassword(const QString &name, const QString &host, const QString &user, const QString &pw)
{
    for (int i = 0; i < m_hosts.size(); i++) {
        QVariantMap m = m_hosts.at(i).toMap();
        if (m.value("name").toString() == name && m.value("host").toString() == host && m.value("user").toString() == user) {
            m["password"] = pw;
            m_hosts[i] = m;
            persistHosts();
            return;
        }
    }
}

QString Manager::knownHost(const QString &host, int port) const
{
    return QSettings().value("known/" + host.toLower() + ":" + QString::number(port)).toString();
}

void Manager::rememberHost(const QString &host, int port, const QString &fp)
{
    QSettings().setValue("known/" + host.toLower() + ":" + QString::number(port), fp);
}

// ---------------------------------------------------------------- sessions & layout

void Manager::connectHost(int index)
{
    if (index < 0 || index >= m_hosts.size()) return;
    open(m_hosts.at(index).toMap());
}

bool Manager::quickConnect(const QString &spec)
{
    QString t = spec.trimmed();
    if (t.startsWith("ssh ")) t = t.mid(4).trimmed();
    int at = t.lastIndexOf('@');
    QString user = at > 0 ? t.left(at) : QString("root");
    QString rest = at >= 0 ? t.mid(at + 1) : t;
    int port = 22;
    int colon = rest.lastIndexOf(':');
    if (colon > 0 && rest.indexOf(':') == colon) { port = rest.mid(colon + 1).toInt(); rest = rest.left(colon); }
    if (rest.isEmpty() || port <= 0 || port > 65535) return false;
    QVariantMap h;
    h["name"] = rest; h["host"] = rest; h["port"] = port; h["user"] = user; h["useKey"] = true;
    // Remember it, so it shows up on the home page next time.
    bool known = false;
    foreach (const QVariant &v, m_hosts) {
        QVariantMap m = v.toMap();
        if (m.value("host") == rest && m.value("user") == user && m.value("port").toInt() == port) { known = true; h = m; }
    }
    if (!known) { m_hosts.append(h); persistHosts(); }
    open(h);
    return true;
}

void Manager::open(const QVariantMap &host)
{
    Session *s = new Session(this, host, this);
    m_sessions.append(s);
    emit sessionsChanged();
    int slot = m_focus;
    if (m_grid && m_slots[slot]) {
        for (int i = 0; i < 4; i++) if (!m_slots[i]) { slot = i; break; }
    }
    m_slots[slot] = s;
    m_focus = slot;
    touchLayout();
    setPage("workspace");
    s->start();
}

void Manager::place(Session *s, int slot)
{
    int j = slotOf(s);
    if (j == slot) return;
    if (j >= 0) { QPointer<Session> t = m_slots[slot]; m_slots[slot] = m_slots[j]; m_slots[j] = t; }
    else m_slots[slot] = s;
}

int Manager::slotOf(QObject *o) const
{
    for (int i = 0; i < 4; i++) if (o && m_slots[i].data() == o) return i;
    return -1;
}

void Manager::placeFocused(int slot)
{
    slot = qBound(0, slot, 3);
    Session *s = focused();
    if (s) place(s, slot);
    m_focus = slot;
    m_grid = true;
    touchLayout();
    if (s) emit shortcut(QString("toast:") + QStringList(QStringList() << "Top left" << "Top right" << "Bottom left" << "Bottom right").at(slot));
}

void Manager::moveFocus(int dx, int dy)
{
    int col = qBound(0, (m_focus & 1) + dx, 1), row = qBound(0, (m_focus >> 1) + dy, 1);
    setFocusSlot(row * 2 + col);
}

void Manager::toggleZoom() { setGrid(!m_grid); }

void Manager::cycle(int dir)
{
    if (m_sessions.isEmpty()) return;
    Session *cur = focused();
    int n = m_sessions.size();
    int start = cur ? m_sessions.indexOf(cur) : (dir > 0 ? -1 : 0);
    for (int k = 1; k <= n; k++) {
        Session *c = m_sessions.at(((start + dir * k) % n + n) % n);
        int at = slotOf(c);
        if (c == cur || (at >= 0 && at != m_focus)) continue;   // shown elsewhere: skip
        m_slots[m_focus] = c;
        touchLayout();
        return;
    }
}

void Manager::show(QObject *o)
{
    Session *s = qobject_cast<Session *>(o);
    if (!s) return;
    int at = slotOf(s);
    if (at >= 0) m_focus = at;
    else {
        int slot = m_focus;
        if (m_grid && m_slots[slot]) for (int i = 0; i < 4; i++) if (!m_slots[i]) { slot = i; break; }
        m_slots[slot] = s;
        m_focus = slot;
    }
    touchLayout();
    setPage("workspace");
}

void Manager::clearSlot(int slot)
{
    if (slot < 0 || slot > 3) return;
    m_slots[slot] = 0;
    touchLayout();
}

void Manager::closeSession(QObject *o)
{
    Session *s = qobject_cast<Session *>(o);
    if (!s) return;
    int at = slotOf(s);
    s->close();
    m_sessions.removeAll(s);
    if (at >= 0) {
        m_slots[at] = 0;
        // Fill the hole with a connection that isn't on screen.
        foreach (Session *c, m_sessions) if (slotOf(c) < 0) { m_slots[at] = c; break; }
    }
    s->deleteLater();
    emit sessionsChanged();
    if (!m_grid && !focused()) {
        bool any = false;
        for (int i = 0; i < 4; i++) if (m_slots[i]) { m_focus = i; any = true; break; }
        if (!any) setPage("home");
    }
    if (m_sessions.isEmpty()) setPage("home");
    touchLayout();
}

// ---------------------------------------------------------------- keys

QByteArray Manager::identity() { return m_key; }

void Manager::newKey()
{
    unsigned char pk[32], sk[64];
    crypto_sign_keypair(pk, sk);
    m_key = QByteArray(reinterpret_cast<char *>(sk), 64);
    memset(sk, 0, sizeof sk);
    QSettings().setValue("key", m_key.toBase64());
    emit keyChanged();
}

QString Manager::publicKey() const
{
    QByteArray blob = SshClient::publicKeyBlob(m_key);
    return "ssh-ed25519 " + QString::fromLatin1(blob.toBase64()) + " e7ssh@nokia-e7";
}

QString Manager::keyFingerprint() const { return SshClient::fingerprint(SshClient::publicKeyBlob(m_key)); }

void Manager::copyPublicKey()
{
    QApplication::clipboard()->setText(publicKey());
    emit shortcut("toast:Public key copied");
}

static QStringList keyDirs()
{
    QStringList d;
#ifdef Q_OS_SYMBIAN
    d << "E:/" << "F:/" << "C:/Data/" << "E:/Others/" << "C:/Data/Others/";
#else
    d << QDir::homePath() + "/.ssh/" << QDir::homePath() + "/";
#endif
    return d;
}

QString Manager::exportPublicKey()
{
    foreach (const QString &dir, keyDirs()) {
        if (!QDir(dir).exists()) continue;
        QFile f(dir + "e7ssh_id_ed25519.pub");
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            f.write(publicKey().toUtf8() + "\n");
            QString path = QDir::toNativeSeparators(f.fileName());
            emit shortcut("toast:Saved " + path);
            return path;
        }
    }
    emit shortcut("toast:Could not save the key");
    return QString();
}

// Unencrypted OpenSSH ed25519 key ("id_ed25519") from a memory card or C:/Data.
QString Manager::importKey()
{
    foreach (const QString &dir, keyDirs()) {
        QFile f(dir + "id_ed25519");
        if (!f.open(QIODevice::ReadOnly)) continue;
        QByteArray text = f.readAll();
        int a = text.indexOf("-----BEGIN OPENSSH PRIVATE KEY-----"), b = text.indexOf("-----END OPENSSH PRIVATE KEY-----");
        if (a < 0 || b < a) return "Not an OpenSSH key: " + f.fileName();
        QByteArray raw = QByteArray::fromBase64(text.mid(a + 35, b - a - 35).replace("\n", "").replace("\r", ""));
        if (!raw.startsWith(QByteArray("openssh-key-v1", 15))) return "Not an OpenSSH key";
        SshReader r(raw, 15);
        QByteArray cipher = r.str(); r.str(); r.str();
        if (cipher != "none") return "The key has a passphrase: remove it first (ssh-keygen -p)";
        if (r.u32() != 1) return "Expected one key";
        r.str();
        SshReader p(r.str());
        if (!r.ok() || p.u32() != p.u32()) return "Damaged key file";
        if (p.str() != "ssh-ed25519") return "Only ed25519 keys are supported";
        QByteArray pub = p.str(), sec = p.str();
        if (!p.ok() || pub.size() != 32 || sec.size() != 64) return "Damaged key file";
        m_key = sec;
        QSettings().setValue("key", m_key.toBase64());
        emit keyChanged();
        return "Imported " + QDir::toNativeSeparators(f.fileName());
    }
    return "Put id_ed25519 in the root of the memory card (E:) or C:/Data";
}

bool Manager::eventFilter(QObject *o, QEvent *e)
{
    if (e->type() != QEvent::KeyPress || !o->isWidgetType()) return QObject::eventFilter(o, e);
    QKeyEvent *k = static_cast<QKeyEvent *>(e);
    Qt::KeyboardModifiers mods = k->modifiers();
    int key = k->key();

    if ((mods & Qt::ControlModifier) && (mods & Qt::ShiftModifier)
        && !(mods & Qt::GroupSwitchModifier)) {
        bool handled = true;
        switch (key) {
        case Qt::Key_Q: placeFocused(0); break;
        case Qt::Key_W: placeFocused(1); break;
        case Qt::Key_A: placeFocused(2); break;
        case Qt::Key_S: placeFocused(3); break;
        case Qt::Key_Left: moveFocus(-1, 0); break;
        case Qt::Key_Right: moveFocus(1, 0); break;
        case Qt::Key_Up: moveFocus(0, -1); break;
        case Qt::Key_Down: moveFocus(0, 1); break;
        case Qt::Key_Space: case Qt::Key_Return: case Qt::Key_Enter: case Qt::Key_Z: toggleZoom(); break;
        case Qt::Key_J: cycle(-1); break;
        case Qt::Key_K: cycle(1); break;
        case Qt::Key_N: emit shortcut("new"); break;
        case Qt::Key_H: setPage(m_page == "home" && !m_sessions.isEmpty() ? "workspace" : "home"); break;
        case Qt::Key_X: if (focused()) closeSession(focused()); break;
        case Qt::Key_V: if (focused()) focused()->paste(); break;
        case Qt::Key_Slash: case Qt::Key_Question: emit shortcut("help"); break;
        default: handled = false;
        }
        if (handled) { if (m_page == "home" && key != Qt::Key_H && key != Qt::Key_N && key != Qt::Key_Question && key != Qt::Key_Slash && !m_sessions.isEmpty()) setPage("workspace"); return true; }
    }

    // Everything else goes to the focused terminal, unless a text field
    // (a dialog) has the focus.
    if (m_page != "workspace" || !focused() || !m_view) return QObject::eventFilter(o, e);
    if (!focused()->prompt().isEmpty() || focused()->commandMode()) return QObject::eventFilter(o, e);
    QGraphicsItem *fi = m_view->scene() ? m_view->scene()->focusItem() : 0;
    QGraphicsObject *fo = fi ? fi->toGraphicsObject() : 0;
    const bool terminalInput = fo && fo->objectName() == "termInput";
    if (fo && !terminalInput) {
        QByteArray cls = fo->metaObject()->className();
        if (cls.contains("TextInput") || cls.contains("TextEdit")) return QObject::eventFilter(o, e);
    }
    // Soft keys / camera / call keys stay with the system.
    if (key == Qt::Key_Context1 || key == Qt::Key_Context2 || key == Qt::Key_Call || key == Qt::Key_Hangup
        || key == Qt::Key_Menu || key == Qt::Key_Camera || key == Qt::Key_VolumeUp || key == Qt::Key_VolumeDown)
        return QObject::eventFilter(o, e);
    if (key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt
        || key == Qt::Key_AltGr || key == Qt::Key_Meta)
        return QObject::eventFilter(o, e);

    const bool terminalKey = (key >= Qt::Key_Escape && key <= Qt::Key_Delete)
        || (key >= Qt::Key_Home && key <= Qt::Key_PageDown)
        || (key >= Qt::Key_F1 && key <= Qt::Key_F12)
        || key == Qt::Key_Select;
    const bool control = (mods & Qt::ControlModifier) && !(mods & Qt::GroupSwitchModifier)
        && !((mods & Qt::AltModifier) && !k->text().isEmpty() && k->text().at(0).isPrint());
#ifndef Q_OS_SYMBIAN
    const bool meta = (mods & Qt::AltModifier) && !(mods & Qt::GroupSwitchModifier)
        && !(mods & Qt::ControlModifier);
#else
    const bool meta = false;  // Let the phone's input method interpret Fn and symbol keys.
#endif
    if (terminalInput && !terminalKey && !control && !meta)
        return QObject::eventFilter(o, e);
    focused()->key(key, int(mods), k->text());
    return true;
}
