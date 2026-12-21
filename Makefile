MyProductName = "NEO SSHFS-Win"
# folder and registry key: the same as SSHFS-Win, which NEO SSHFS-Win replaces
MyInstallName = "SSHFS-Win"
MyCompanyName = "G. Krebs IT Service"
MyDescription = "SSHFS for Windows with stable file IDs"
MyProductVersion = "2026.1"
MyProductStage = "NEO"
MyVersion = 3.7.$(shell date '+%y%j')
ifeq ($(shell uname -m),x86_64)
	MyArch = x64
else
	MyArch = x86
endif

CertIssuer = "DigiCert"
CrossCert = "DigiCert High Assurance EV Root CA.crt"

PrjDir	= $(shell pwd)
BldDir	= .build/$(MyArch)
DistDir = $(BldDir)/dist
SrcDir	= $(BldDir)/src
RootDir	= $(BldDir)/root
WixDir	= $(BldDir)/wix
Status	= $(BldDir)/status
# cygwin-console-helper: when sshfs gives ssh a pty (-o password_stdin), Cygwin 3.6
# runs it hidden to own a console without a window; without it Cygwin falls back to
# AllocConsole(), which opens a visible window (in Windows Terminal, if that is the
# default terminal) for every ssh connection and every reconnect.
# ssh-keygen, ssh-keyscan: sshfs-win checks host keys before mounting and keeps
# changed ones for "sshfs-win hostkey" (see sshfs-win.c).
BinExtra= ssh cygwin-console-helper ssh-keygen ssh-keyscan #bash ls mount
MsiName = neosshfs-win-$(MyVersion)-$(MyArch)
# one MSI per language: <culture>:<file name suffix>
Cultures= de-de:de en-us:en

export PATH := $(shell cygpath -au "$$WIX")/bin:$(PATH)

# WiX SDK (DTF, MakeSfxCA): $WIX/SDK with the WiX installer, $WIX/bin/sdk with the binaries ZIP
WixSdk	= $(shell w="$$(cygpath -au "$$WIX")"; if [ -d "$$w/SDK" ]; then echo "$$w/SDK"; else echo "$$w/bin/sdk"; fi)
Csc	= $(shell cygpath -au "$$WINDIR")/Microsoft.NET/Framework64/v4.0.30319/csc.exe
NeoCa	= $(WixDir)/NeoCustomActions.CA.dll
Candle	= candle -nologo -arch $(MyArch) -pedantic\
	-dMyProductName=$(MyProductName)\
	-dMyInstallName=$(MyInstallName)\
	-dMyCompanyName=$(MyCompanyName)\
	-dMyDescription=$(MyDescription)\
	-dMyProductVersion=$(MyProductVersion)\
	-dMyProductStage=$(MyProductStage)\
	-dMyVersion=$(MyVersion)\
	-dMyArch=$(MyArch)\
	-dNeoCaDll="$(shell cygpath -aw $(NeoCa))"

goal: $(Status) $(Status)/done

$(Status):
	mkdir -p $(Status)

$(Status)/done: $(Status)/dist
	touch $(Status)/done

$(Status)/dist: $(Status)/wix
	mkdir -p $(DistDir)
	for c in $(Cultures); do \
		f=$(MsiName)-$${c#*:}.msi; \
		cp $(WixDir)/$$f $(DistDir) || exit 1; \
		tools/signtool sign \
			/ac tools/$(CrossCert) \
			/i $(CertIssuer) \
			/n $(MyCompanyName) \
			/d $(MyDescription) \
			/fd sha1 \
			/t http://timestamp.digicert.com \
			"$$(cygpath -aw $(DistDir)/$$f)" || \
			echo "SIGNING FAILED! The product has been successfully built, but not signed." 1>&2; \
	done
	touch $(Status)/dist

$(Status)/wix: $(Status)/sshfs-win $(Status)/ca sshfs-win.wxs NEO-SSHFS-Win.txt installer/neo_de-de.wxl installer/neo_en-us.wxl
	mkdir -p $(WixDir)
	cp sshfs-win.wxs $(WixDir)/
	$(Candle)\
		-o "$(shell cygpath -aw $(WixDir)/sshfs-win.wixobj)"\
		"$(shell cygpath -aw $(WixDir)/sshfs-win.wxs)"
	heat dir $(shell cygpath -aw $(RootDir))\
		-nologo -dr INSTALLDIR -cg C.Main -srd -ke -sreg -gg -sfrag\
		-o $(shell cygpath -aw $(WixDir)/root.wxs)
	$(Candle)\
		-o "$(shell cygpath -aw $(WixDir)/root.wixobj)"\
		"$(shell cygpath -aw $(WixDir)/root.wxs)"
	for c in $(Cultures); do \
		light -nologo\
			-o "$$(cygpath -aw $(WixDir)/$(MsiName)-$${c#*:}.msi)"\
			-ext WixUIExtension\
			-cultures:$${c%%:*}\
			-loc "$$(cygpath -aw installer/neo_$${c%%:*}.wxl)"\
			-b $(RootDir)\
			"$$(cygpath -aw $(WixDir)/root.wixobj)"\
			"$$(cygpath -aw $(WixDir)/sshfs-win.wixobj)" || exit 1; \
	done
	touch $(Status)/wix

# Test package: the German MSI, but it fails on purpose after installing
# the files, to check that an installed SSHFS-Win is restored
rollbacktest: $(Status)/wix
	$(Candle) -dNeoRollbackTest=1\
		-o "$(shell cygpath -aw $(WixDir)/sshfs-win-rollbacktest.wixobj)"\
		"$(shell cygpath -aw $(WixDir)/sshfs-win.wxs)"
	light -nologo\
		-o "$(shell cygpath -aw $(WixDir)/$(MsiName)-rollbacktest.msi)"\
		-ext WixUIExtension\
		-cultures:de-de\
		-loc "$(shell cygpath -aw installer/neo_de-de.wxl)"\
		-b $(RootDir)\
		"$(shell cygpath -aw $(WixDir)/root.wixobj)"\
		"$(shell cygpath -aw $(WixDir)/sshfs-win-rollbacktest.wixobj)"

$(Status)/ca: installer/NeoCustomActions.cs installer/CustomAction.config
	mkdir -p $(WixDir)
	cp "$(WixSdk)/Microsoft.Deployment.WindowsInstaller.dll" installer/NeoCustomActions.cs installer/CustomAction.config $(WixDir)/
	cd $(WixDir) && "$(Csc)" -nologo -target:library -optimize+\
		-reference:Microsoft.Deployment.WindowsInstaller.dll\
		-reference:System.Management.dll\
		-out:NeoCustomActions.dll NeoCustomActions.cs
	cd $(WixDir) && "$(WixSdk)/MakeSfxCA.exe"\
		"$$(cygpath -aw NeoCustomActions.CA.dll)"\
		"$$(cygpath -aw "$(WixSdk)/$(MyArch)/sfxca.dll")"\
		"$$(cygpath -aw NeoCustomActions.dll)"\
		"$$(cygpath -aw CustomAction.config)"\
		"$$(cygpath -aw Microsoft.Deployment.WindowsInstaller.dll)"
	touch $(Status)/ca

$(Status)/sshfs-win: $(Status)/root sshfs-win.c
	gcc -Wall -o $(RootDir)/bin/sshfs-win sshfs-win.c -ladvapi32
	strip $(RootDir)/bin/sshfs-win
	touch $(Status)/sshfs-win

$(Status)/root: $(Status)/make
	mkdir -p $(RootDir)/{bin,dev/{mqueue,shm},etc}
	(cygcheck $(SrcDir)/sshfs/build/sshfs; for f in $(BinExtra); do cygcheck /usr/bin/$$f; done) |\
		tr -d '\r' | tr '\\' / | xargs cygpath -au | grep '^/usr/bin/' | sort | uniq |\
		while read f; do cp $$f $(RootDir)/bin; done
	cp $(SrcDir)/sshfs/build/sshfs $(RootDir)/bin
	strip $(RootDir)/bin/sshfs
	for f in $(BinExtra); do cp /usr/bin/$$f $(RootDir)/bin; done
	cp -R $(PrjDir)/etc $(RootDir)
	touch $(Status)/root

$(Status)/make: $(Status)/config
	cd $(SrcDir)/sshfs/build && ninja
	touch $(Status)/make

$(Status)/config: $(Status)/patch
	mkdir -p $(SrcDir)/sshfs/build
	cd $(SrcDir)/sshfs/build && meson ..
	touch $(Status)/config

$(Status)/patch: $(Status)/clone
	cd $(SrcDir)/sshfs && for f in $(PrjDir)/patches/*.patch; do patch --binary -p1 <$$f; done
	touch $(Status)/patch

$(Status)/clone:
	mkdir -p $(SrcDir)
	git clone $(PrjDir)/sshfs $(SrcDir)/sshfs
	touch $(Status)/clone

clean:
	git clean -dffx
