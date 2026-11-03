#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

#---------------------------------------------------------------------------------
# TARGET is the name of the output
# BUILD is the directory where object files & intermediate files will be placed
# SOURCES is a list of directories containing source code
# DATA is a list of directories containing data files
# INCLUDES is a list of directories containing header files
# ROMFS is the directory containing data to be added to RomFS, relative to the Makefile (Optional)
#
# NO_ICON: if set to anything, do not use icon.
# NO_NACP: if set to anything, no .nacp file is generated.
# APP_TITLE is the name of the app stored in the .nacp file (Optional)
# APP_AUTHOR is the author of the app stored in the .nacp file (Optional)
# APP_VERSION is the version of the app stored in the .nacp file (Optional)
# APP_TITLEID is the titleID of the app stored in the .nacp file (Optional)
# ICON is the filename of the icon (.jpg), relative to the project folder.
#   If not set, it attempts to use one of the following (in this order):
#     - <Project name>.jpg
#     - icon.jpg
#     - <libnx folder>/default_icon.jpg
#
# CONFIG_JSON is the filename of the NPDM config file (.json), relative to the project folder.
#   If not set, it attempts to use one of the following (in this order):
#     - <Project name>.json
#     - config.json
#   If a JSON file is provided or autodetected, an ExeFS PFS0 (.nsp) is built instead
#   of a homebrew executable (.nro). This is intended to be used for sysmodules.
#   NACP building is skipped as well.
#---------------------------------------------------------------------------------
TARGET		:=	pes21_nx
APP_TITLE	:=	FootballNX 27
APP_AUTHOR	:=	Androswitch Project
APP_VERSION	:=	2.1.0
# Shared FNX Ronaldo artwork for local and CI builds.
ICON		:=	icon.jpg
BUILD		:=	build
SOURCES		:=	source
DATA		:=	data
INCLUDES	:=	include
#ROMFS	:=	romfs

#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
ARCH	:=	-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
LTOFLAGS := -flto=auto -fuse-linker-plugin
# build-wsl.ps1 compiles from a fresh isolated cache directory. Normalize
# that directory out of debug data and compiler-generated paths so two clean
# builds from identical inputs produce the same ELF/NRO bytes.
REPROFLAGS := -ffile-prefix-map=$(CURDIR)=. -fdebug-prefix-map=$(CURDIR)=.
DIAGNOSTICS ?= 0
PERF_TRACE ?= 0
NEAR_CAMERA_TRACE ?= 0
STARTUP_RENDER_AUDIT ?= 0
# The 6v6 native experiment is opt-in and is packaged separately.
PES_MINI_SOCCER_EXPERIMENT ?= 0
# This flag controls only the hidden offline DEV provider. ONLINEDEV uses
# server-authorized TEST account capabilities; PRODUCTION has no demo clock.
MANAGER_LEAGUE_DEV_CLOCK ?= 1
# Inter Miami original-ID/MLS integration is part of the stable runtime.
# Keep the variable as an opt-out build switch for rollback and bisecting.
PES_EXPERIMENT_INTER_MIAMI ?= 1
# Current club membership/order/shirt data is sourced from PESDB Authentic.
# Keep this detachable while the first all-team candidate is hardware-tested.
PES_PESDB_RUNTIME_ROSTERS ?= 1
# Use the authoritative PESDB base OVR for every imported player in custom
# selector/Game Plan surfaces.  Set to 0 for a quick rollback to native OVR.
PES_PESDB_AUTHORITATIVE_OVR ?= 1
# Build only with the matching PES21PLAYERMIGRATION canary OBB. The normal
# release remains on the established roster/catalog until hardware sign-off.
PES_PLAYER_MIGRATION_CANARY ?= 0
PES_LOOSE_CPK_FULL ?= 0
PES_EXPECTED_PATCH_OBB_SIZE ?= 0
LINK_BUILD_ID ?=

ifeq ($(strip $(LINK_BUILD_ID)),)
LINK_BUILD_ID_FLAG := -Wl,--build-id=sha1
else
LINK_BUILD_ID_FLAG := -Wl,--build-id=0x$(LINK_BUILD_ID)
endif

CFLAGS	:=	-g -Wall -O3 -ffunction-sections -fno-omit-frame-pointer $(LTOFLAGS) $(REPROFLAGS) \
			$(ARCH) $(DEFINES)

CFLAGS	+=	$(INCLUDE) -D__SWITCH__ -DNDEBUG \
			-DPES_NX_VERSION=\"$(APP_VERSION)\"
CFLAGS += -DMANAGER_LEAGUE_DEV_CLOCK=$(MANAGER_LEAGUE_DEV_CLOCK)
CFLAGS += -DPES_MINI_SOCCER_EXPERIMENT=$(PES_MINI_SOCCER_EXPERIMENT)

ifneq ($(strip $(LINK_BUILD_ID)),)
CFLAGS	+=	-DPESNX_BUILD_ID=\"$(LINK_BUILD_ID)\"
endif

ifeq ($(DIAGNOSTICS),1)
CFLAGS	+=	-UNDEBUG -DDEBUG_LOG=1
endif

ifeq ($(PERF_TRACE),1)
CFLAGS	+=	-DPERF_TRACE=1
endif

ifeq ($(NEAR_CAMERA_TRACE),1)
CFLAGS	+=	-DNEAR_CAMERA_TRACE=1
endif

ifeq ($(STARTUP_RENDER_AUDIT),1)
CFLAGS	+=	-DSTARTUP_RENDER_AUDIT=1
endif

CFLAGS	+=	-DPES_EXPERIMENT_INTER_MIAMI=$(PES_EXPERIMENT_INTER_MIAMI)
CFLAGS	+=	-DPES_PESDB_RUNTIME_ROSTERS=$(PES_PESDB_RUNTIME_ROSTERS)
CFLAGS	+=	-DPES_PESDB_AUTHORITATIVE_OVR=$(PES_PESDB_AUTHORITATIVE_OVR)
CFLAGS	+=	-DPES_PLAYER_MIGRATION_CANARY=$(PES_PLAYER_MIGRATION_CANARY)
CFLAGS	+=	-DPES_LOOSE_CPK_FULL=$(PES_LOOSE_CPK_FULL)
CFLAGS	+=	-DPES_EXPECTED_PATCH_OBB_SIZE=$(PES_EXPECTED_PATCH_OBB_SIZE)

CXXFLAGS	:= $(CFLAGS)

ASFLAGS	:=	-g $(ARCH) $(REPROFLAGS)
LDFLAGS	=	-specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) $(LTOFLAGS) -Wl,-Map,$(notdir $*.map) \
			-Wl,--wrap=nouveau_mm_allocate -Wl,--wrap=nouveau_mm_free \
			-Wl,--wrap=nouveau_mm_free_work \
			$(LINK_BUILD_ID_FLAG)

LIBS	:= -lopenal -lSDL2 -lmpg123 \
			-lEGL -lGLESv2 -lglapi -ldrm_nouveau -lpng -lcurl -lz -lnx -lm

#---------------------------------------------------------------------------------
# list of directories containing libraries, this must be the top level containing
# include and lib
#---------------------------------------------------------------------------------
LIBDIRS	:= $(PORTLIBS) $(LIBNX)


#---------------------------------------------------------------------------------
# no real need to edit anything past this point unless you need to add additional
# rules for different file extensions
#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export TOPDIR	:=	$(CURDIR)

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
			$(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
# Only runtime blobs belong in bin2o. JSON files under data/ are generator
# metadata and must not be linked into the NRO.
BINFILES	:=	$(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.bin)))

#---------------------------------------------------------------------------------
# use CXX for linking C++ projects, CC for standard C
#---------------------------------------------------------------------------------
export LD	:=	$(CXX)

export OFILES_BIN	:=	$(addsuffix .o,$(BINFILES))
export OFILES_SRC	:=	$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES 	:=	$(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN	:=	$(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

ifeq ($(strip $(CONFIG_JSON)),)
	jsons := $(wildcard *.json)
	ifneq (,$(findstring $(TARGET).json,$(jsons)))
		export APP_JSON := $(TOPDIR)/$(TARGET).json
	else
		ifneq (,$(findstring config.json,$(jsons)))
			export APP_JSON := $(TOPDIR)/config.json
		endif
	endif
else
	export APP_JSON := $(TOPDIR)/$(CONFIG_JSON)
endif

ifeq ($(strip $(ICON)),)
	icons := $(wildcard *.jpg)
	ifneq (,$(findstring $(TARGET).jpg,$(icons)))
		export APP_ICON := $(TOPDIR)/$(TARGET).jpg
	else
		ifneq (,$(findstring icon.jpg,$(icons)))
			export APP_ICON := $(TOPDIR)/icon.jpg
		endif
	endif
else
	export APP_ICON := $(TOPDIR)/$(ICON)
endif

ifeq ($(strip $(NO_ICON)),)
	export NROFLAGS += --icon=$(APP_ICON)
endif

ifeq ($(strip $(NO_NACP)),)
	export NROFLAGS += --nacp=$(CURDIR)/$(TARGET).nacp
endif

ifneq ($(APP_TITLEID),)
	export NACPFLAGS += --titleid=$(APP_TITLEID)
endif

ifneq ($(ROMFS),)
	export NROFLAGS += --romfsdir=$(CURDIR)/$(ROMFS)
endif

.PHONY: $(BUILD) clean all

#---------------------------------------------------------------------------------
all: $(BUILD)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

#---------------------------------------------------------------------------------
clean:
	@echo clean ...
ifeq ($(strip $(APP_JSON)),)
	@rm -fr $(BUILD) $(TARGET).nro $(TARGET).nacp $(TARGET).elf
else
	@rm -fr $(BUILD) $(TARGET).nsp $(TARGET).nso $(TARGET).npdm $(TARGET).elf
endif


#---------------------------------------------------------------------------------
else
.PHONY:	all

DEPENDS	:=	$(OFILES:.o=.d)

#---------------------------------------------------------------------------------
# main targets
#---------------------------------------------------------------------------------
ifeq ($(strip $(APP_JSON)),)

all	:	$(OUTPUT).nro

ifeq ($(strip $(NO_NACP)),)
$(OUTPUT).nro	:	$(OUTPUT).elf $(OUTPUT).nacp
else
$(OUTPUT).nro	:	$(OUTPUT).elf
endif

# Repackage incremental builds when only the launcher artwork changes.
# Keep the ELF first: the devkitPro recipe uses $< as its input.
ifeq ($(strip $(NO_ICON)),)
$(OUTPUT).nro : $(APP_ICON)
endif

else

all	:	$(OUTPUT).nsp

$(OUTPUT).nsp	:	$(OUTPUT).nso $(OUTPUT).npdm

$(OUTPUT).nso	:	$(OUTPUT).elf

endif

$(OUTPUT).elf	:	$(OFILES)

$(OFILES_SRC)	: $(HFILES_BIN)

#---------------------------------------------------------------------------------
# you need a rule like this for each extension you use as binary data
#---------------------------------------------------------------------------------
%.bin.o	%_bin.h :	%.bin
#---------------------------------------------------------------------------------
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

#---------------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------------
