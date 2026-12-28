#include "e7pad_game.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>
#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#endif

namespace {

const char *const kDeadzoneKeys[] = { "leftDeadzone", "rightDeadzone" };
const char *const kSensitivityKeys[] = { "leftSensitivity", "rightSensitivity" };

QString gameProfile()
{
    return QFileInfo(QCoreApplication::applicationFilePath()).completeBaseName();
}

int percent(float value)
{
    return qRound(value * 100.0f);
}

int maximumMotionDeadzone(e7pad::MotionMode mode)
{
    return mode == e7pad::GyroAim ? 40 : 20;
}

class GamepadDialog : public QDialog {
public:
    GamepadDialog(QWidget *parent, e7pad::GameMotion &input, bool motionFirst)
        : QDialog(parent), motion(input)
    {
        setWindowTitle(tr("Controller settings"));
        setAttribute(Qt::WA_DeleteOnClose);
#ifdef Q_OS_SYMBIAN
        setAttribute(Qt::WA_LockLandscapeOrientation);
#endif
        setWindowModality(Qt::ApplicationModal);

        e7pad_stick_settings config;
        e7pad_get_stick_settings(&config);
        QVBoxLayout *outer = new QVBoxLayout(this);
        QVBoxLayout *layout = outer;
        if (motion.type() != e7pad::NoMotion) {
            QTabWidget *tabs = new QTabWidget;
            QWidget *sticks = new QWidget;
            layout = new QVBoxLayout(sticks);
            tabs->addTab(sticks, tr("Sticks"));
            tabs->addTab(makeMotionPage(), tr("Motion"));
            if (motionFirst) tabs->setCurrentIndex(1);
            outer->addWidget(tabs);
        }
        autoDeadzone = new QCheckBox(tr("Automatic dead zone"));
        autoDeadzone->setChecked(config.auto_deadzone != 0);
        layout->addWidget(autoDeadzone);
        QLabel *hint = new QLabel(tr("Release both sticks before applying automatic calibration."));
        hint->setWordWrap(true);
        layout->addWidget(hint);

        QGridLayout *grid = new QGridLayout;
        layout->addLayout(grid);
        grid->addWidget(new QLabel(tr("Left stick")), 0, 1);
        grid->addWidget(new QLabel(tr("Right stick")), 0, 2);
        grid->addWidget(new QLabel(tr("Dead zone")), 1, 0);
        grid->addWidget(new QLabel(tr("Sensitivity")), 2, 0);
        for (int stick = 0; stick < E7PAD_STICKS; ++stick) {
            deadzone[stick] = new QSpinBox;
            deadzone[stick]->setRange(0, 50);
            deadzone[stick]->setSuffix(QLatin1String("%"));
            deadzone[stick]->setValue(percent(config.deadzone[stick]));
            deadzone[stick]->setDisabled(autoDeadzone->isChecked());
            connect(autoDeadzone, SIGNAL(toggled(bool)), deadzone[stick], SLOT(setDisabled(bool)));
            grid->addWidget(deadzone[stick], 1, stick + 1);

            sensitivity[stick] = new QSpinBox;
            sensitivity[stick]->setRange(25, 300);
            sensitivity[stick]->setSingleStep(5);
            sensitivity[stick]->setSuffix(QLatin1String("%"));
            sensitivity[stick]->setValue(percent(config.sensitivity[stick]));
            grid->addWidget(sensitivity[stick], 2, stick + 1);
        }

        QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        connect(buttons, SIGNAL(accepted()), this, SLOT(accept()));
        connect(buttons, SIGNAL(rejected()), this, SLOT(reject()));
        outer->addWidget(buttons);
    }

    void accept()
    {
        e7pad_stick_settings config;
        QSettings prefs(QSettings::IniFormat, QSettings::UserScope, "e7pad-sticks", gameProfile());
        config.auto_deadzone = autoDeadzone->isChecked();
        prefs.setValue("autoDeadzone", config.auto_deadzone != 0);
        for (int stick = 0; stick < E7PAD_STICKS; ++stick) {
            const int dz = deadzone[stick]->value();
            const int gain = sensitivity[stick]->value();
            config.deadzone[stick] = dz / 100.0f;
            config.sensitivity[stick] = gain / 100.0f;
            prefs.setValue(kDeadzoneKeys[stick], dz);
            prefs.setValue(kSensitivityKeys[stick], gain);
        }
        e7pad_set_stick_settings(&config);
        if (motion.type() != e7pad::NoMotion) {
            e7pad::MotionSettings settings(motion.type());
            settings.enabled = motionEnabled->isChecked();
            settings.inverted = motionInverted->isChecked();
            settings.deadzone = motionDeadzone->value();
            settings.sensitivity = motionSensitivity->value();
            prefs.beginGroup("motion");
            prefs.setValue("enabled", settings.enabled);
            prefs.setValue("inverted", settings.inverted);
            prefs.setValue("deadzone", settings.deadzone);
            prefs.setValue("sensitivity", settings.sensitivity);
            prefs.endGroup();
            motion.configure(settings, recenter->isChecked());
        }
        prefs.sync();
        QDialog::accept();
    }

private:
    QWidget *makeMotionPage()
    {
        const bool gyro = motion.type() == e7pad::GyroAim;
        const e7pad::MotionSettings &settings = motion.config();
        QWidget *page = new QWidget;
        QVBoxLayout *layout = new QVBoxLayout(page);
        motionEnabled = new QCheckBox(gyro ? tr("Motion aim while holding L2")
                                      : motion.type() == e7pad::TiltMove ? tr("Tilt to move") : tr("Tilt to steer"));
        motionEnabled->setChecked(settings.enabled);
        layout->addWidget(motionEnabled);
        QLabel *hint = new QLabel(gyro ? tr("Hold L2. Turn the pad to aim left or right, and raise or lower the trigger edge to aim up or down. If the gyro is unavailable, dip either side to turn.")
                                       : tr("Hold the pad in your neutral position. The left stick can take over anytime."));
        hint->setWordWrap(true);
        layout->addWidget(hint);

        QGridLayout *grid = new QGridLayout;
        layout->addLayout(grid);
        motionDeadzone = new QSpinBox;
        motionDeadzone->setRange(0, maximumMotionDeadzone(motion.type()));
        motionDeadzone->setSuffix(gyro ? tr(" deg/s") : tr(" deg"));
        motionDeadzone->setValue(settings.deadzone);
        grid->addWidget(new QLabel(tr("Dead zone")), 0, 0);
        grid->addWidget(motionDeadzone, 0, 1);
        motionSensitivity = new QSpinBox;
        motionSensitivity->setRange(25, 300);
        motionSensitivity->setSingleStep(5);
        motionSensitivity->setSuffix(QLatin1String("%"));
        motionSensitivity->setValue(settings.sensitivity);
        grid->addWidget(new QLabel(tr("Sensitivity")), 1, 0);
        grid->addWidget(motionSensitivity, 1, 1);
        motionInverted = new QCheckBox(tr("Invert left/right"));
        motionInverted->setChecked(settings.inverted);
        grid->addWidget(motionInverted, 0, 2);
        recenter = new QPushButton(tr("Recenter on OK"));
        recenter->setCheckable(true);
        recenter->setAutoDefault(false);
        grid->addWidget(recenter, 1, 2);
        return page;
    }

    e7pad::GameMotion &motion;
    QCheckBox *autoDeadzone;
    QSpinBox *deadzone[E7PAD_STICKS], *sensitivity[E7PAD_STICKS];
    QCheckBox *motionEnabled, *motionInverted;
    QSpinBox *motionDeadzone, *motionSensitivity;
    QPushButton *recenter;
};

class GamepadUi : public QObject {
public:
    GamepadUi(QObject *owner, e7pad::GameMotion &input) : QObject(owner), motion(input)
    {
        QSettings prefs(QSettings::IniFormat, QSettings::UserScope, "e7pad-sticks", gameProfile());
        e7pad_stick_settings config;
        e7pad_get_stick_settings(&config);
        config.auto_deadzone = prefs.value("autoDeadzone", config.auto_deadzone != 0).toBool();
        for (int stick = 0; stick < E7PAD_STICKS; ++stick) {
            config.deadzone[stick] = prefs.value(kDeadzoneKeys[stick], percent(config.deadzone[stick])).toInt() / 100.0f;
            config.sensitivity[stick] = prefs.value(kSensitivityKeys[stick], percent(config.sensitivity[stick])).toInt() / 100.0f;
        }
        e7pad_set_stick_settings(&config);
        if (motion.type() != e7pad::NoMotion) {
            prefs.beginGroup("motion");
            e7pad::MotionSettings settings(motion.type());
            settings.enabled = prefs.value("enabled", settings.enabled).toBool();
            settings.inverted = prefs.value("inverted", settings.inverted).toBool();
            settings.deadzone = qBound(0, prefs.value("deadzone", settings.deadzone).toInt(),
                                      maximumMotionDeadzone(motion.type()));
            settings.sensitivity = qBound(25, prefs.value("sensitivity", settings.sensitivity).toInt(), 300);
            motion.configure(settings);
        }
#ifdef Q_OS_SYMBIAN
        startTimer(2000);
#endif
    }

    bool eventFilter(QObject *, QEvent *event)
    {
        if (event->type() != QEvent::KeyPress && event->type() != QEvent::ShortcutOverride)
            return false;
        const QKeyEvent *key = static_cast<QKeyEvent *>(event);
        bool isG = key->key() == Qt::Key_G;
#ifdef Q_OS_SYMBIAN
        isG = isG || key->nativeScanCode() == 'G';
#endif
        if (!isG || key->modifiers() != Qt::ControlModifier || QApplication::activeModalWidget())
            return false;
        QWidget *window = QApplication::activeWindow();
        if (!window) return false;
        event->accept();
        if (event->type() == QEvent::KeyPress && !key->isAutoRepeat())
            e7pad::showGamepadSettings(window, motion, false);
        return true;
    }

protected:
#ifdef Q_OS_SYMBIAN
    void timerEvent(QTimerEvent *)
    {
        // Keyboard-free play can be idle to Symbian even while the game is running.
        // Use the GUI timer so this also works before the controller connects.
        QWidget *window = QApplication::activeWindow();
        if (window && window->isVisible()) User::ResetInactivityTime();
    }
#endif

private:
    e7pad::GameMotion &motion;
};

} // namespace

void e7pad::installGamepadSettings(QObject *owner, GameMotion &motion)
{
    if (qApp) qApp->installEventFilter(new GamepadUi(owner, motion));
}

void e7pad::setMotionEnabled(GameMotion &motion, bool on)
{
    MotionSettings settings = motion.config();
    settings.enabled = on;
    motion.configure(settings, true);
    QSettings prefs(QSettings::IniFormat, QSettings::UserScope, "e7pad-sticks", gameProfile());
    prefs.setValue("motion/enabled", on);
}

void e7pad::showGamepadSettings(QWidget *parent, GameMotion &motion, bool motionFirst)
{
    if (parent && !QApplication::activeModalWidget())
        (new GamepadDialog(parent, motion, motionFirst))->show();
}
