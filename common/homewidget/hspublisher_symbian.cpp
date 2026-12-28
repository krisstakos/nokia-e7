// Home-screen widget through hswidgetpublisher.dll, loaded at run time.
// See hs/README.md for where the ABI details come from.
#include "hspublisher.h"
#include <e32std.h>
#include <string>
#include "hs/hsdataobserver.h"

namespace {

// Ordinals from hs/hswidgetpublisheru.def.
enum {
    OrdRemove = 9,             // void HsWidgetPublisher::removeHsWidget(string x3)
    OrdPublish = 10,           // void HsWidgetPublisher::publishHsWidget(HsWidget&)
    OrdCtor = 11,              // HsWidgetPublisher::HsWidgetPublisher(IHsDataObserver*)  (C1)
    OrdDtor = 13,              // HsWidgetPublisher::~HsWidgetPublisher()                (D1)
    OrdSetItemStr = 16,        // void HsWidget::setItem(string, string)
    OrdCreateWithDesc = 32,    // HsWidget& HsWidgetPublisher::createHsWidgetWithDesc(string x5)
    OrdStringCtor = 118,      // libstdcpp: _ZNSsC1EPKcRKSaIcE
    OrdDelete = 988           // libstdcpp: _ZdlPv
};

// The ROM publisher uses original STLport, while the Qt SDK uses STLport v5.
// Construct arguments with the ROM runtime and release their buffers with its
// operator delete, which is what the publisher's inlined string destructor uses.
typedef void (*StringCtorFn)(void *self, const char *text, const void *allocator);
typedef void (*DeleteFn)(void *memory);

class NativeString
{
public:
    NativeString(const char *text, StringCtorFn ctor, DeleteFn release)
        : m_release(release)
    {
        const char allocator = 0; // std::allocator<char> in the ROM is stateless.
        ctor(&m_value, text, &allocator);
    }

    ~NativeString() { m_release(m_value.start); }
    const void *argument() const { return &m_value; }

private:
    NativeString(const NativeString &);
    NativeString &operator=(const NativeString &);

    struct {
        char *start;
        char *finish;
        char *endOfStorage;
        TUint streamPosition;
    } m_value;
    DeleteFn m_release;
};

// ARM EABI passes a by-value C++ string by address. When the publisher
// calls the observer, the observer only needs the event, not the strings.
class NativeObserver
{
public:
    virtual void handleEvent(const void *, Hs::IHsDataObserver::EEvent event) = 0;
    virtual void handleItemEvent(const void *, const void *, Hs::IHsDataObserver::EItemEvent event) = 0;
};

typedef void (*CtorFn)(void *self, NativeObserver *observer);
typedef void (*DtorFn)(void *self);
typedef void *(*CreateFn)(void *self, const void *, const void *, const void *, const void *, const void *);
typedef void (*PublishFn)(void *self, void *widget);
typedef void (*RemoveFn)(void *self, const void *, const void *, const void *);
typedef void (*SetItemFn)(void *widget, const void *, const void *);

const char *const KTemplate = "wideimage";     // the DLL maps it to "posterwideimage"
const char *const KImageItem = "image1";

class SymbianHsPublisher : public HsPublisher, public NativeObserver
{
public:
    SymbianHsPublisher(Listener *l, const char *name, const char *id, const char *desc, const char *icon)
        : m_listener(l), m_name(name), m_id(id), m_desc(desc), m_icon(icon), m_publisher(0), m_widget(0) {}

    ~SymbianHsPublisher()
    {
        if (m_publisher) {
            try { m_dtor(m_publisher); } catch (...) {}
            User::Free(m_publisher);
        }
        m_lib.Close();
        m_strings.Close();
    }

    bool init()
    {
        if (m_lib.Load(_L("hswidgetpublisher.dll")) != KErrNone)
            return false;
        if (m_strings.Load(_L("libstdcpp.dll")) != KErrNone)
            return false;
        m_stringCtor = (StringCtorFn)m_strings.Lookup(OrdStringCtor);
        m_stringDelete = (DeleteFn)m_strings.Lookup(OrdDelete);
        m_ctor = (CtorFn)m_lib.Lookup(OrdCtor);
        m_dtor = (DtorFn)m_lib.Lookup(OrdDtor);
        m_create = (CreateFn)m_lib.Lookup(OrdCreateWithDesc);
        m_remove = (RemoveFn)m_lib.Lookup(OrdRemove);
        m_publish = (PublishFn)m_lib.Lookup(OrdPublish);
        m_setItem = (SetItemFn)m_lib.Lookup(OrdSetItemStr);
        if (!m_stringCtor || !m_stringDelete || !m_ctor || !m_dtor ||
            !m_create || !m_publish || !m_setItem)
            return false;
        // The object is one std::auto_ptr; leave plenty of room anyway.
        void *mem = User::AllocZ(64);
        if (!mem)
            return false;
        try {
            m_ctor(mem, this);
        } catch (...) {
            User::Free(mem);
            return false;
        }
        m_publisher = mem;
        return true;
    }

    void *widget()
    {
        if (m_widget)
            return m_widget;
        // This publisher owns its local widget object. Reuse the same content
        // ID when publishing from a new process.
        try {
            NativeString type(KTemplate, m_stringCtor, m_stringDelete);
            NativeString name(m_name.c_str(), m_stringCtor, m_stringDelete);
            NativeString id(m_id.c_str(), m_stringCtor, m_stringDelete);
            NativeString description(m_desc.c_str(), m_stringCtor, m_stringDelete);
            NativeString icon(m_icon.c_str(), m_stringCtor, m_stringDelete);
            m_widget = m_create(m_publisher, type.argument(), name.argument(), id.argument(),
                                description.argument(), icon.argument());
        } catch (...) {
            m_widget = 0;
        }
        return m_widget;
    }

    bool publishImage(const char *path)
    {
        void *w = widget();
        if (!w)
            return false;
        try {
            NativeString item(KImageItem, m_stringCtor, m_stringDelete);
            NativeString image(path, m_stringCtor, m_stringDelete);
            m_setItem(w, item.argument(), image.argument());
            m_publish(m_publisher, w);
        } catch (...) {
            return false;
        }
        return true;
    }

    bool remove()
    {
        if (!m_remove)
            return false;
        try {
            NativeString type(KTemplate, m_stringCtor, m_stringDelete);
            NativeString name(m_name.c_str(), m_stringCtor, m_stringDelete);
            NativeString id(m_id.c_str(), m_stringCtor, m_stringDelete);
            m_remove(m_publisher, type.argument(), name.argument(), id.argument());
            m_widget = 0;
        } catch (...) {
            return false;
        }
        return true;
    }

    // IHsDataObserver
    void handleEvent(const void *, Hs::IHsDataObserver::EEvent event)
    {
        if (event == Hs::IHsDataObserver::EActivate || event == Hs::IHsDataObserver::EResume)
            m_listener->widgetShown();
    }
    void handleItemEvent(const void *, const void *, Hs::IHsDataObserver::EItemEvent event)
    {
        if (event == Hs::IHsDataObserver::ESelect)
            m_listener->widgetSelected();
    }

private:
    Listener *m_listener;
    std::string m_name, m_id, m_desc, m_icon;
    RLibrary m_lib;
    RLibrary m_strings;
    void *m_publisher;
    void *m_widget;
    StringCtorFn m_stringCtor;
    DeleteFn m_stringDelete;
    CtorFn m_ctor;
    DtorFn m_dtor;
    CreateFn m_create;
    RemoveFn m_remove;
    PublishFn m_publish;
    SetItemFn m_setItem;
};

} // namespace

HsPublisher *HsPublisher::create(Listener *listener, const char *name, const char *id,
                                 const char *description, const char *icon)
{
    SymbianHsPublisher *p = new SymbianHsPublisher(listener, name, id, description, icon);
    if (!p->init()) {
        delete p;
        return 0;
    }
    return p;
}
