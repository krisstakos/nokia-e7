#ifndef FOREGROUND_BRIGHTNESS_H
#define FOREGROUND_BRIGHTNESS_H

#include <QObject>
#include <QTimer>
#include <e32base.h>
#include <f32file.h>
#include <w32std.h>

class CRepository;

class ForegroundBrightness : public QObject, private CActive
{
    Q_OBJECT

public:
    ForegroundBrightness();
    ~ForegroundBrightness();

private slots:
    void updateForFocus();

private:
    void startL();
    void requestEvent();
    void update(bool trackFocus);
    bool eligible() const;
    void RunL();
    void DoCancel();

    RWsSession m_ws;
    RWindowGroup m_group;
    CWsScreenDevice *m_screen;
    CRepository *m_repository;
    RMutex m_mutex;
    RFs m_files;
    QTimer m_release;
    TInt m_appGroup;
    bool m_started;
};

#endif
