#ifndef MANAGER_H
#define MANAGER_H

// App state shared with QML as "ssh": saved hosts, open sessions, the
// four-quadrant layout, the phone's own key and known host keys.
//
// Layout: four slots (0 top-left, 1 top-right, 2 bottom-left, 3 bottom-right).
// "grid" shows all four; otherwise the focused slot fills the screen.
// Hardware-keyboard combos (Ctrl+Shift+...) are caught here, before QML:
//   Q W / A S        put the current connection in that quadrant (split view)
//   arrows           move focus between quadrants
//   Space or Enter   zoom: focused quadrant full screen <-> 2x2 split
//   J / K            previous / next connection in this quadrant
//   N  new connection   H  home (hosts)   X  close connection   V  paste   ?  help
#include <QObject>
#include <QVariantList>
#include <QVariantMap>
#include <QPointer>
#include <QStringList>

class Session;
class QDeclarativeView;

class Manager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList hosts READ hosts NOTIFY hostsChanged)
    Q_PROPERTY(QVariantList sessions READ sessions NOTIFY sessionsChanged)
    Q_PROPERTY(QVariantList panes READ panes NOTIFY layoutChanged)
    Q_PROPERTY(int focusSlot READ focusSlot WRITE setFocusSlot NOTIFY layoutChanged)
    Q_PROPERTY(bool grid READ grid WRITE setGrid NOTIFY layoutChanged)
    Q_PROPERTY(QObject *current READ current NOTIFY layoutChanged)
    Q_PROPERTY(QString page READ page WRITE setPage NOTIFY pageChanged)
    Q_PROPERTY(QString publicKey READ publicKey NOTIFY keyChanged)
    Q_PROPERTY(QString keyFingerprint READ keyFingerprint NOTIFY keyChanged)
    Q_PROPERTY(int fontSingle READ fontSingle WRITE setFontSingle NOTIFY prefsChanged)
    Q_PROPERTY(int fontGrid READ fontGrid WRITE setFontGrid NOTIFY prefsChanged)
    Q_PROPERTY(bool toolbar READ toolbar WRITE setToolbar NOTIFY prefsChanged)
    Q_PROPERTY(int brightness READ brightness WRITE setBrightness NOTIFY prefsChanged)   // 0 auto, else %

public:
    explicit Manager(QObject *parent = 0);
    ~Manager();
    void setView(QDeclarativeView *v) { m_view = v; }

    QVariantList hosts() const { return m_hosts; }
    QVariantList sessions() const;
    QVariantList panes() const;
    int focusSlot() const { return m_focus; }
    void setFocusSlot(int s);
    bool grid() const { return m_grid; }
    void setGrid(bool g);
    QObject *current() const;
    QString page() const { return m_page; }
    void setPage(const QString &p);
    QString publicKey() const;
    QString keyFingerprint() const;
    int fontSingle() const { return m_fontSingle; }
    int fontGrid() const { return m_fontGrid; }
    bool toolbar() const { return m_toolbar; }
    void setFontSingle(int f);
    void setFontGrid(int f);
    void setToolbar(bool b);
    int brightness() const;
    void setBrightness(int percent);

    // for Session
    QByteArray identity();
    QString knownHost(const QString &host, int port) const;
    void rememberHost(const QString &host, int port, const QString &fp);
    void savePassword(const QString &name, const QString &host, const QString &user, const QString &pw);

    Q_INVOKABLE void saveHost(int index, const QVariantMap &host);   // index -1: new
    Q_INVOKABLE void removeHost(int index);
    Q_INVOKABLE void connectHost(int index);
    Q_INVOKABLE bool quickConnect(const QString &spec);              // user@host[:port]
    Q_INVOKABLE void placeFocused(int slot);
    Q_INVOKABLE void moveFocus(int dx, int dy);
    Q_INVOKABLE void toggleZoom();
    Q_INVOKABLE void cycle(int dir);
    Q_INVOKABLE void show(QObject *session);
    Q_INVOKABLE void closeSession(QObject *session);
    Q_INVOKABLE void clearSlot(int slot);
    Q_INVOKABLE void copyPublicKey();
    Q_INVOKABLE QString exportPublicKey();
    Q_INVOKABLE QString importKey();
    Q_INVOKABLE void newKey();
    Q_INVOKABLE int slotOf(QObject *session) const;

    bool eventFilter(QObject *o, QEvent *e);

signals:
    void hostsChanged();
    void sessionsChanged();
    void layoutChanged();
    void pageChanged();
    void keyChanged();
    void prefsChanged();
    void shortcut(const QString &name);   // for QML: "new", "help", "toast:<text>"

private:
    void open(const QVariantMap &host);
    void place(Session *s, int slot);
    void persistHosts();
    void touchLayout();
    Session *focused() const;

    QDeclarativeView *m_view;
    QVariantList m_hosts;
    QList<Session *> m_sessions;
    QPointer<Session> m_slots[4];
    int m_focus;
    bool m_grid;
    QString m_page;
    QByteArray m_key;
    int m_fontSingle, m_fontGrid;
    bool m_toolbar;
};

#endif
