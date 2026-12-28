// Private: the Qt object behind e7brightness.h (needs moc).
#ifndef E7BRIGHTNESS_P_H
#define E7BRIGHTNESS_P_H
#include <QObject>
class QTimer;
class CHWRMLight;

class E7Brightness : public QObject
{
    Q_OBJECT
public:
    static E7Brightness *instance();
    void apply(int percent);
    int level() const { return m_level; }
private slots:
    void renew();
private:
    E7Brightness();
    ~E7Brightness();
    void release();
    bool active() const;
    int m_level;
    bool m_reserved;
    QTimer *m_timer;
    CHWRMLight *m_light;
};
#endif
