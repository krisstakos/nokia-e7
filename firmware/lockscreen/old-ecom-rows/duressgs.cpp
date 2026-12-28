// duressgsplugin.dll: the rows "Duress PIN" and "Wrong code limit" in Settings > Phone > Phone
// management > Security settings. An ECom plugin like Nokia's devencgsplugin.dll ("Encryption");
// registered by a record in ROFS1's ecom-0-0.spi (duressgs.rss, added by the editor).
// The rows only show the values and call secuistyle.dll, which asks the lock code and has the screens.
#include <e32base.h>
#include <ecom/implementationproxy.h>
#include "gsplugin.h"

extern "C" IMPORT_C TInt SecUiStyleWipeOptions(TInt aPage);
extern "C" IMPORT_C TBool SecUiStyleWipeValue(TInt aPage, TDes& aValue);

const TInt KUidRow0 = 0xE1A570CB;      // + page: implementation and view UIDs, see duressgs.rss

class CDuressRow : public CGSPluginInterface
    {
public:
    CDuressRow(TInt aPage) : iPage(aPage) {}
    static CDuressRow* NewPinL() { return NewL(0); }
    static CDuressRow* NewLimitL() { return NewL(1); }
    static CDuressRow* NewL(TInt aPage)
        {
        CDuressRow* self = new (ELeave) CDuressRow(aPage);
        CleanupStack::PushL(self);
        self->BaseConstructL();
        CleanupStack::Pop(self);
        return self;
        }
    // CAknView: never shown as a view, the row opens secuistyle's screen instead
    TUid Id() const { return TUid::Uid(KUidRow0 + iPage); }
    void DoActivateL(const TVwsViewId&, TUid, const TDesC8&) {}
    void DoDeactivate() {}
    // CGSPluginInterface
    void GetCaptionL(TDes& aCaption) const
        {
        if (iPage == 0) aCaption.Copy(_L("Duress PIN")); else aCaption.Copy(_L("Wrong code limit"));
        }
    void GetValueL(TInt aKey, TDes& aValue)
        {
        aValue.Zero();
        if (aKey == 1) SecUiStyleWipeValue(iPage, aValue);
        }
    void HandleSelectionL(TInt) { SecUiStyleWipeOptions(iPage); }
    TInt ItemType() { return 4; }          // call HandleSelectionL; with the default 1 Settings opens Id() as a view
    TInt PluginProviderCategory() const { return KGSPluginProviderInternal; }
    TBool Visible() const { TBuf<32> v; return SecUiStyleWipeValue(iPage, v); }
private:
    TInt iPage;
    };

const TImplementationProxy KTable[] =
    {
    IMPLEMENTATION_PROXY_ENTRY(KUidRow0, CDuressRow::NewPinL),
    IMPLEMENTATION_PROXY_ENTRY(KUidRow0 + 1, CDuressRow::NewLimitL)
    };

EXPORT_C const TImplementationProxy* ImplementationGroupProxy(TInt& aCount)
    {
    aCount = sizeof(KTable) / sizeof(KTable[0]);
    return KTable;
    }
