// e7brightness for QML: view.rootContext()->setContextProperty("brightness", new E7BrightnessQml(&app));
//   Text { text: "Brightness: " + brightness.name }   MouseArea { onClicked: brightness.cycle() }
#ifndef E7BRIGHTNESS_QML_H
#define E7BRIGHTNESS_QML_H
#include <QObject>
#include <QString>
#include "e7brightness.h"

class E7BrightnessQml : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int level READ level WRITE setLevel NOTIFY changed)       // 0 auto, else %
    Q_PROPERTY(QString name READ name NOTIFY changed)                   // Auto / Low / Mid / High
public:
    // Starts the saved level (default Mid).
    explicit E7BrightnessQml(QObject *parent = 0) : QObject(parent) { e7brightness_init(); }
    int level() const { return e7brightness_level(); }
    QString name() const { return QString::fromLatin1(e7brightness_name(level())); }
    void setLevel(int percent) { if (percent != level()) { e7brightness_set(percent); emit changed(); } }
    Q_INVOKABLE int cycle() { const int l = e7brightness_cycle(); emit changed(); return l; }
signals:
    void changed();
};
#endif
