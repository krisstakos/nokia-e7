# The rows in Settings: duressgsplugin.dll and its ECom registration.
link=(arm-none-symbianelf-ld --gc-sections --target1-abs --no-undefined --nostdlib --no-enum-size-warning
    -Ttext 0x80000 -Tdata 0x400000 --shared --entry=_E32Dll -u _E32Dll -L. -L"$lib/udeb" -L"$lib/lib" -L"$gccdir" -L"$root/gcc/arm-none-symbianelf/lib")
libs=(-l:edll.lib -l:edllstub.lib -l:usrt2_2.lib -l:euser.dso -l:cone.dso -l:eikcore.dso -l:avkon.dso -l:ecom.dso
    -l:dfpaeabi.dso -l:drtaeabi.dso -l:scppnwdl.dso -lsupc++ -lgcc)
compile -fno-rtti "$src/gsstub.cpp" -o gsstub.o
stub='gsecomplugin{000a0200}[1020723c].dll'
"${link[@]}" --soname "$stub" -o gsstub.sym gsstub.o "${libs[@]}"
C=_ZN18CGSPluginInterface K=_ZNK18CGSPluginInterface
names=(- ${C}11CreateIconLE4TUid ${C}16HandleSelectionLEi ${C}16CustomOperationLEPvS0_ gsunused4 ${C}9GetValueLEiR6TDes16
    ${C}8ItemTypeEv ${C}C2Ev gsunused8 gsunused9 ${C}D2Ev ${K}22PluginProviderCategoryEv ${K}7VisibleEv gsunused13 gsunused14
    ${C}10Reserved15Ev ${C}10Reserved16Ev gsunused17 gsunused18)
{ echo EXPORTS; for i in $(seq 18); do printf '\t%s @ %d NONAME\n' "${names[$i]}" "$i"; done; } > gsstub.def
elf2e32 --version=10.2 --sid=0x1020723c --uid1=0x10000079 --uid2=0x1000008d --uid3=0x1020723c --vid=0 --targettype=DLL \
    --elfinput=gsstub.sym --output=gsstub.dll --definput=gsstub.def --linkas="$stub" --dso=gsstub.dso \
    --libpath="$lib/lib" --libpath="$lib/udeb" --fpu=softvfp --compressionmethod=none
# no TRAP or cleanup by destructors in it: only the tables that let a leave pass through (3 KB less)
compile -fno-rtti -fno-exceptions -funwind-tables "$src/duressgs.cpp" -o duressgs.o
"${link[@]}" --soname 'duressgsplugin{000a0000}[e1a570ca].dll' -o duressgs.sym duressgs.o -l:gsstub.dso -l:secuistyle.dso "${libs[@]}"
printf 'EXPORTS\n\t_Z24ImplementationGroupProxyRi @ 1 NONAME\n' > duressgs.def
elf2e32 --version=10.0 --sid=0xe1a570ca --uid1=0x10000079 --uid2=0x10009d8d --uid3=0xe1a570ca --vid=0 --targettype=PLUGIN \
    --elfinput=duressgs.sym --output=duressgsplugin.dll --definput=duressgs.def --linkas='duressgsplugin{000a0000}[e1a570ca].dll' \
    --libpath=. --libpath="$lib/lib" --libpath="$lib/udeb" --fpu=softvfp --compressionmethod=none --capability=All-TCB
arm-none-symbianelf-cpp -P -undef -nostdinc -I"$inc" "$src/duressgs.rss" duressgs.rpp
"$root/eka2/bin/rcomp" -u -oduressgsplugin.rsc -sduressgs.rpp
echo "built $target/duressgsplugin.dll"
