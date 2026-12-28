// Only to make an import library for gsecomplugin.dll (see build.sh); never shipped or run.
#include "gsplugin.h"
EXPORT_C CGSPluginInterface::CGSPluginInterface() {}
EXPORT_C CGSPluginInterface::~CGSPluginInterface() {}
EXPORT_C void CGSPluginInterface::GetValueL(TInt, TDes&) {}
EXPORT_C void CGSPluginInterface::HandleSelectionL(TInt) {}
EXPORT_C TInt CGSPluginInterface::ItemType() { return 1; }
EXPORT_C TInt CGSPluginInterface::Reserved16() { return 0; }
EXPORT_C CGulIcon* CGSPluginInterface::CreateIconL(const TUid) { return NULL; }
EXPORT_C TInt CGSPluginInterface::PluginProviderCategory() const { return 3; }
EXPORT_C TAny* CGSPluginInterface::CustomOperationL(TAny*, TAny*) { return NULL; }
EXPORT_C TBool CGSPluginInterface::Visible() const { return ETrue; }
EXPORT_C void CGSPluginInterface::Reserved15() {}
#define X(n) extern "C" EXPORT_C void gsunused##n() {}
X(4) X(8) X(9) X(13) X(14) X(17) X(18)
