#ifndef HSPUBLISHER_H
#define HSPUBLISHER_H

// Thin, STL-free front for the Symbian^3 home-screen widget publisher, so the
// Qt code doesn't have to include Open C++ headers. Symbian only.
class HsPublisher
{
public:
    class Listener {
    public:
        virtual void widgetSelected() = 0;   // the user tapped the widget
        virtual void widgetShown() = 0;      // added to / resumed on the home screen
    protected:
        ~Listener() {}
    };
    // 0 if the phone has no hswidgetpublisher.dll or the service failed.
    // name: shown in "Add content"; id: unique per app; icon: e.g. "uid(0xE1A57004)".
    static HsPublisher *create(Listener *listener, const char *name, const char *id,
                               const char *description, const char *icon);
    virtual ~HsPublisher() {}
    // Shows the image file (a public path, the home screen reads it) on the widget.
    virtual bool publishImage(const char *path) = 0;
    virtual bool remove() = 0;
};

#endif
