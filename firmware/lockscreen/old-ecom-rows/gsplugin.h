// The interface of a Settings (gsapp.exe) plugin, as gsecomplugin.dll 10.2 of Belle Refresh
// 111.040.1511 has it. Nokia's header is not in the SDK: this is read from the virtual tables of
// gsecomplugin.dll and devencgsplugin.dll (the "Encryption" row). Only the order of the virtual
// functions and the size matter; the names are ours. gsstub.cpp gives them the DLL's ordinals.
#ifndef GSPLUGIN_H
#define GSPLUGIN_H
#include <aknview.h>

class CGSPluginInterface : public CAknView
    {
public:
    IMPORT_C CGSPluginInterface();                                     // 7
    IMPORT_C ~CGSPluginInterface();                                    // 10
    virtual void GetCaptionL(TDes& aCaption) const = 0;
    IMPORT_C virtual void GetValueL(TInt aKey, TDes& aValue);          // 5: aKey 1 = the text of the row
    IMPORT_C virtual void HandleSelectionL(TInt aSelectionType);       // 2: opens Id() as a view
    IMPORT_C virtual TInt ItemType();                                  // 6: 1 = opens Id(), 4 = an action
    IMPORT_C virtual TInt Reserved16();                                // 16: 0
    IMPORT_C virtual class CGulIcon* CreateIconL(const TUid aIconType);// 1
    IMPORT_C virtual TInt PluginProviderCategory() const;              // 11: 3 = third party
    IMPORT_C virtual TAny* CustomOperationL(TAny* a1, TAny* a2);       // 3: NULL
    IMPORT_C virtual TBool Visible() const;                            // 12: ETrue
    IMPORT_C virtual void Reserved15();                                // 15
public:
    TUid iDtor_ID_Key;      // 0x50, set by ECom
    TInt iOrder;            // 0x54
    };
typedef char TSizeCheck[sizeof(CGSPluginInterface) == 0x58 ? 1 : -1];

const TInt KGSPluginProviderInternal = 0x053489d2;     // what devencgsplugin.dll returns
#endif
