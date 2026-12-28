#ifndef DEFINES_H_
#define DEFINES_H_

#include "c64/vic.h"
#include "c64/charwin.h"

// Screencodes
#define SC_SPACE 0x20
#define SC_REVSPACE 0xa0

// PETSCII character and control codes
#define CH_CURS_UP 145    // Petscii control code for Cursor Up
#define CH_CURS_DOWN 17   // Petscii control code for Cursor Down
#define CH_CURS_LEFT 157  // Petscii control code for Cursor Left
#define CH_CURS_RIGHT 29  // Petscii control code for Cursor Right
#define CH_PI 222         // Petscii control code for Pi
#define CH_HOME 19        // Petscii control code for Home (HOME)
#define CH_CLEAR 147      // Petscii control code for Clear (SHIFT+HOME)
#define CH_DEL 20         // Petscii control code for delete (DEL)
#define CH_INS 148        // Petscii control code for Insert (SHIFT+DEL)
#define CH_ENTER 13       // Petscii control code for enter (RETURN)
#define CH_STOP 3         // Petscii control code for stop (STOP)
#define CH_RUN 10         // Petscii control code for run (SHIFT+STOP)
#define CH_TAB 9          // Petscii control code for tab (TAB)
#define CH_LIRA 92        // Petscii control code for pound sign
#define CH_ESC 27         // Petscii control code for escape (ESC)
#define CH_FONT_LOWER 14  // Petscii control code for lower case font
#define CH_FONT_UPPER 142 // Petscii control code for upper case font
#define CH_ARROW_UP 94    // Petscii control code for arrow up
#define CH_ARROW_LEFT 95  // Petscii control code for arrow left
#define CH_SPACE 32       // Petscii code and Screencode for space
#define CH_MINUS 45       // Screencode for minus
#define CH_BLACK 144      // Petscii control code for black           CTRL-1
#define CH_WHITE 5        // Petscii control code for white           CTRL-2
#define CH_DRED 28        // Petscii control code for dark red        CTRL-3
#define CH_LCYAN 159      // Petscii control code for light cyan      CTRL-4
#define CH_LPURPLE 156    // Petscii control code for light purple    CTRL-5
#define CH_DGREEN 30      // Petscii control code for dark green      CTRL-6
#define CH_DBLUE 31       // Petscii control code for dark blue       CTRL-7
#define CH_LYELLOW 158    // Petscii control code for light yellow    CTRL-8
#define CH_RVSON 18       // Petscii control code for RVS ON          CTRL-9
#define CH_RVSOFF 146     // Petscii control code for RVS OFF         CTRL-0
#define CH_DPURPLE 129    // Petscii control code for dark purple     C=-1
#define CH_DYELLOW 149    // Petscii control code for dark yellow     C=-2
#define CH_LRED 150       // Petscii control code for light red       C=-3
#define CH_DCYAN 151      // Petscii control code for dark cyan       C=-4
#define CH_DGREY 152      // Petscii control code for dark grey       C=-5
#define CH_LGREEN 153     // Petscii control code for light green     C=-6
#define CH_LBLUE 154      // Petscii control code for light blue      C=-7
#define CH_LGREY 155      // Petscii control code for light grey      C=-8
#define CH_F1 133         // Petscii control code for F1
#define CH_F2 137         // Petscii control code for F2
#define CH_F3 134         // Petscii control code for F3
#define CH_F4 138         // Petscii control code for F4
#define CH_F5 135         // Petscii control code for F5
#define CH_F6 139         // Petscii control code for F6
#define CH_F7 136         // Petscii control code for F7
#define CH_F8 140         // Petscii control code for F8
#define CH_LARROW 0x5f    // Petscii code for left arrow
#define CH_UARROW 0x5e    // Petscii code for up arrow
#define CH_POUND 0x5c     // Petscii code for pound sign

// Command flag values
#define COMMAND_CMD 0x01
#define COMMAND_REU 0x02
#define COMMAND_IMGA 0x04
#define COMMAND_IMGB 0x08
#define COMMAND_UCIPRG 0x10 // Program from an Ultimate path (path/file in ASCII), loaded via the REU
#define COMMAND_UCICRT 0x20 // Cartridge file (.crt) from an Ultimate path (path/file in ASCII), started by the firmware
#define COMMAND_ULTFILE (COMMAND_UCIPRG | COMMAND_UCICRT) // Slot.path/file are an Ultimate path, not a drive's

// Execute flag values
#define EXEC_MOUNT 0x01
#define EXEC_COMMA1 0x02
#define EXEC_DEMO 0x10

// Config version and defaults
// Bumped 2->3 for the SlotStruct.partition field (see below): v2 slot files
// have "uboot64 x mol" watermark bytes in what is now the partition field
// (old default-slot-creation code stamped that string across the whole
// padding[] array), so cfgvs<3 must be sanitized by a migration tool
// (uboot_upd23) rather than trusted as-is -- see project memory
// project_uci315_compat.md.
// Bumped 3->4 (v4.0.0) for SlotStruct.settings (GitHub #22): the slot grew
// from 1360 to 1616 bytes. The cartridge converts v1, v2 and v3 files at
// start-up (src/convert.c).
#define CFGVERSION 0x04
#define V3_SLOT_SIZE 1360   // SlotStruct of format v2 and v3
#define V3_SLOT_FIELDS 1349 // its bytes up to and including partition (the rest is padding)

#define OK 0
#define ERROR -1
#define ABORT +1

// Define highest device ID allowed (30, the highest possible ID, has no place
// in iec_devices[]: its entry 22 is ID 4)
#define MAXDEVID 29

// Firmware 3.15+ SoftIEC partition number reserved for the optional
// auto-created "whole filesystem at root" partition (cfg.iec_root_partition).
// Chosen far outside the 1-3 range the Ultimate's own partition-add GUI
// suggests, so it never collides with a partition the user created themselves.
#define RESERVED_ROOT_PARTITION 254

// Define slot number and REU start location
#define SLOTS 18
#define SLOT_REU_START 0
#define SAVE_BUF_SIZE 500

// Define max length of paths and filenames, plus 1 for zero termination
#define MAXPATHLEN 256
#define MAXFILENAME 51
#define MAXHOSTLENGTH 81
#define NTP_SERVERS 3

// Start-up feedback (ConfigStruct.verbose), as in DMBoot v5
#define VERBOSE_SILENT 0 // Spinner only
#define VERBOSE_ON 1     // Messages
#define VERBOSE_WAIT 2   // Messages, then wait for a key
#define VERBOSE_OPTIONS 3
#define MAXMENUNAME 31
#define MAXCOMMAND 81

// Min function
#ifndef min
#define min(a, b) ((a) < (b) ? (a) : (b))
#endif

// Global variables
extern char path[8][MAXFILENAME];
extern char pathfile[MAXFILENAME];
extern char pathdevice;
extern char pathrunboot;
extern char depth;
extern char trace;
extern char comma1;
extern char demomode;
extern char commandflag;
extern char mountflag;
extern char reuflag;
extern char addmountflag;
extern char runmountflag;
extern char currentpartition;
extern const char UBOOT_PARTITION_NAME[]; // "UBOOT", identity-charmap-protected -- see src/core.c
extern int reudetected;
struct SlotStruct
{
    char cfgvs;
    char path[MAXPATHLEN];
    char menu[MAXMENUNAME];
    char file[MAXFILENAME];
    char cmd[MAXCOMMAND];
    char reu_image[MAXFILENAME];
    char reu_path[MAXPATHLEN];
    char reusize;
    char runboot;
    char device;
    char command;
    char image_a_path[MAXPATHLEN];
    char image_a_file[MAXFILENAME];
    char image_a_id;
    char image_b_path[MAXPATHLEN];
    char image_b_file[MAXFILENAME];
    char image_b_id;
    char isdefault; // 1 = this slot auto-boots after the configured timeout; strictly == 1, never != 0 (legacy slot files hold 'u' filler here)
    char partition; // Firmware 3.15+ SoftIEC partition to select (via CP) before booting; 0 = none
                     // (pre-3.15 behavior). Consumes one byte of the padding below; old slot files
                     // read this back as 0 since that byte was always zero-filled padding before.
    char settings[MAXPATHLEN]; // Format v4: full Ultimate path (ASCII) of the slot's own settings
                               // file, chosen in the file browser (GitHub #22); empty = look for
                               // <image or program>.cfg automatically
    char padding[11]; // Padding to make structure size a multiple of 16 (1616), also room for future use
};
extern struct SlotStruct Slot;
struct ColorPalette
{
    char background;
    char border;
    char header1;
    char header2;
    char text;
    char text_input;
    char key;
    char diritem_normal;
    char diritem_select;
    char error;
    char ok;
};
struct ConfigStruct
{
    char version;
    char timeon;
    char host[MAXHOSTLENGTH];
    long secondsfromutc;
    char verbose;
    struct ColorPalette colors;
    char timeoutidx; // Index into timeoutlist[]/timeoutseconds[]; 0 = auto-boot timeout off
    char iec_root_partition; // Firmware 3.15+: auto-create/select a SoftIEC partition at filesystem
                              // root (see RESERVED_ROOT_PARTITION). 0 = off (default). Appended field:
                              // safe for old config files, which read this back as 0 via readconfigfile()'s
                              // memset+min-copy load.
    char host2[MAXHOSTLENGTH]; // Second NTP server, tried when the first fails; empty = off.
    char host3[MAXHOSTLENGTH]; // Third NTP server. Both appended in v4.0.0: an older, shorter config
                               // file keeps the defaults set in mainloop() (see readconfigfile()).
    char apply_cfg;            // 1 = apply <program>.cfg/.usr when booting a slot (GitHub #22, firmware
                               // 3.15+). Appended in v4.0.0; default 1, kept for older, shorter files.
};
extern struct ConfigStruct cfg;
extern char imagename[MAXFILENAME];
extern char reufilepath[MAXPATHLEN];
extern char imageaname[MAXFILENAME];
extern char imageapath[MAXPATHLEN];
extern char imageaid;
extern char imagebname[MAXFILENAME];
extern char imagebpath[MAXPATHLEN];
extern char imagebid;
extern char reusize;
extern char reusizelist[8][8];
extern char timeoutlist[5][6];
extern char timeoutseconds[5];
extern char configfilename[11];
extern char slotfilename[11];
extern char configversion;
extern char menuselect;
extern char fb_selection_made;
extern char fb_uci_mode;
extern char inside_mount;
extern char iec_devices[23];
extern char configpath[];
extern char storagepaths[4][8];
extern char iec_hostpaths; // SoftIEC state of the browsed device, see src/core.c
extern char iec_rootok;
extern char iec_inimage;
extern char verbosecounter;

// Import from cartridge back to BASIC code
extern char execute_commands[200];
extern char execute_keys[10];

// Main screen window
extern CharWin cw;

#endif
