/*
 * History.cpp
 *
 * e7 branch: see History.h
 */

#include "History.h"
#include <utf.h>

const TInt KMaxHistoryItems = 10;
const TInt KMaxHistoryFileSize = 16 * 1024;
const TReal64 KSamePlaceDeg = 0.0002; // ~20 m

CDirectionsHistory* CDirectionsHistory::NewL(RFs& aFs, const TDesC& aFileName)
	{
	CDirectionsHistory* self = new (ELeave) CDirectionsHistory(aFs);
	CleanupStack::PushL(self);
	self->ConstructL(aFileName);
	CleanupStack::Pop(self);
	return self;
	}

CDirectionsHistory::CDirectionsHistory(RFs& aFs) :
		iFs(aFs)
	{
	}

CDirectionsHistory::~CDirectionsHistory()
	{
	iItems.Close();
	}

void CDirectionsHistory::ConstructL(const TDesC& aFileName)
	{
	iFileName.Copy(aFileName);
	TRAP_IGNORE(LoadL()); // missing or broken file: empty history
	}

const TDesC& CDirectionsHistory::Name(TInt aIndex) const
	{
	return iItems[aIndex].iName;
	}

TCoordinate CDirectionsHistory::Coord(TInt aIndex) const
	{
	return TCoordinate(iItems[aIndex].iLat, iItems[aIndex].iLon);
	}

void CDirectionsHistory::AddL(const TDesC& aName, const TCoordinate& aCoord)
	{
	TItem item;
	// one line per entry: no line breaks or tabs in the name
	item.iName.Zero();
	for (TInt i = 0; i < aName.Length() && item.iName.Length() < item.iName.MaxLength(); i++)
		{
		TText ch = aName[i];
		if (ch == '\t' && item.iName.Length() == 0)
			continue; // list box format: leading tab
		if (ch < 0x20 || ch == 0x2028 || ch == 0x2029)
			ch = ' ';
		item.iName.Append(ch);
		}
	item.iName.Trim();
	item.iLat = aCoord.Latitude();
	item.iLon = aCoord.Longitude();

	for (TInt i = iItems.Count() - 1; i >= 0; i--)
		{
		if (Abs(iItems[i].iLat - item.iLat) < KSamePlaceDeg
				&& Abs(iItems[i].iLon - item.iLon) < KSamePlaceDeg)
			iItems.Remove(i);
		}
	iItems.InsertL(item, 0);
	while (iItems.Count() > KMaxHistoryItems)
		iItems.Remove(iItems.Count() - 1);
	TRAP_IGNORE(SaveL()); // the list in memory still works
	}

void CDirectionsHistory::LoadL()
	{
	RFile file;
	User::LeaveIfError(file.Open(iFs, iFileName, EFileRead | EFileShareReadersOnly));
	CleanupClosePushL(file);
	TInt size = 0;
	User::LeaveIfError(file.Size(size));
	if (size > KMaxHistoryFileSize)
		size = KMaxHistoryFileSize;
	HBufC8* data = HBufC8::NewLC(size);
	TPtr8 ptr = data->Des();
	User::LeaveIfError(file.Read(ptr, size));

	TPtrC8 rest(*data);
	while (rest.Length() && iItems.Count() < KMaxHistoryItems)
		{
		TInt eol = rest.Locate('\n');
		TPtrC8 line = eol == KErrNotFound ? rest : rest.Left(eol);
		rest.Set(eol == KErrNotFound ? TPtrC8() : rest.Mid(eol + 1));
		if (line.Length() && line[line.Length() - 1] == '\r')
			line.Set(line.Left(line.Length() - 1));

		TLex8 lex(line);
		TItem item;
		if (lex.Val(item.iLat, '.') != KErrNone || lex.Get() != ';')
			continue;
		if (lex.Val(item.iLon, '.') != KErrNone || lex.Get() != ';')
			continue;
		TPtrC8 name = lex.Remainder();
		if (CnvUtfConverter::ConvertToUnicodeFromUtf8(item.iName,
				name.Left(Min(name.Length(), item.iName.MaxLength()))) < 0)
			continue;
		if (item.iName.Length() == 0)
			continue;
		iItems.AppendL(item);
		}
	CleanupStack::PopAndDestroy(2, &file);
	}

void CDirectionsHistory::SaveL()
	{
	TParsePtrC parse(iFileName);
	TInt err = iFs.MkDirAll(parse.DriveAndPath());
	if (err != KErrNone && err != KErrAlreadyExists)
		User::Leave(err);

	RFile file;
	User::LeaveIfError(file.Replace(iFs, iFileName, EFileWrite));
	CleanupClosePushL(file);
	TRealFormat fmt(12, 6);
	fmt.iType = KRealFormatFixed;
	fmt.iPoint = '.';
	fmt.iTriLen = 0;
	TBuf8<64 + 3 * 128> line;
	for (TInt i = 0; i < iItems.Count(); i++)
		{
		line.Zero();
		line.AppendNum(iItems[i].iLat, fmt);
		line.Append(';');
		line.AppendNum(iItems[i].iLon, fmt);
		line.Append(';');
		TBuf8<3 * 128> name;
		CnvUtfConverter::ConvertFromUnicodeToUtf8(name, iItems[i].iName);
		line.Append(name);
		line.Append('\n');
		User::LeaveIfError(file.Write(line));
		}
	CleanupStack::PopAndDestroy(&file);
	}
