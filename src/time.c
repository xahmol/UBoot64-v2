// UBoot64 v2:
// Boot menu for C64 Ultimate enabled devices
// Written in 2023 (v1), 2026 (v2) by Xander Mol
// https://github.com/xahmol/UBoot64-v2
// https://www.idreamtin8bits.com/
//
// Inspired by and code used from DraBrowse:
// DraBrowse (db*) is a simple file browser.
// Originally created 2009 by Sascha Bader.
// Used version adapted by Dirk Jagdmann (doj)
// https://github.com/doj/dracopy
//
// Most of code and functionality ported from:
// DMBoot 128:
// Device Manager Boot Menu for the Commodore 128
// Written in 2020-2023 by Xander Mol
// https://github.com/xahmol/DMBoot
//
// Additionally uses code from:
// - Ultimate 64/II+ Command Library
//   Scott Hutter, Francesco Sblendorio
//   https://github.com/xlar54/ultimateii-dos-lib
// - GenCart64 - cc65 Library for C64 cartridges
//   Joseph Rose, a.k.a. Harry Potter
//   https://sourceforge.net/projects/cc65extra/files/memory%20cfgs/
//   Used for inspiration for building C64 cartridge image with CC65
// - Sidekick64 by frntc
//   https://github.com/frntc/Sidekick64/blob/master/Source/Firmware/C64Side/cart.a
//   Used as inspiration for cartridge init and exit code
// - UUC based on Final Cartridge III by Bart van Leeuwen / bvl1999
//   https://github.com/bvl1999/final_cartridge/blob/master/core/init.s
//   Used for inspiration for building C64 cartridge image with CC65
// - ntp2ultimate by MaxPlap
//   https://github.com/MaxPlap/ntp2ultimate
//   Time via NTP code
// - EPOCH-to-time-date-converter by sidsingh78
//   https://github.com/sidsingh78/EPOCH-to-time-date-converter/blob/master/epoch_conv.c
// - petcom version 1.00 by Craig Bruce, 18-May-1995
//   Convert from PETSCII to ASCII, or vice-versa.
//   https://codebase64.org/doku.php?id=source_conversion
//
// Requires and made possible by the Ultimate II+ cartridge,
// Created by Gideon Zweijtzer
// https://ultimate64.com/
//
// Bart van Leeuwen: For suggesting the default boot slot with
// configurable auto-boot timeout feature.
//
// The code can be used freely as long as you retain
// a notice describing original source and author.
//
// THE PROGRAMS ARE DISTRIBUTED IN THE HOPE THAT THEY WILL BE USEFUL,
// BUT WITHOUT ANY WARRANTY. USE THEM AT YOUR OWN RISK!

// Includes
#include <c64/memmap.h>
#include <c64/charwin.h>
#include <c64/cia.h>
#include <c64/vic.h>
#include <c64/types.h>
#include <c64/sprites.h>
#include <c64/reu.h>
#include <petscii.h>
#include <stdio.h>
#include <string.h>
#include <peekpoke.h>
#include <stdlib.h>
#include <ctype.h>
#include <time.h>
#include "defines.h"
#include "fc3.h"
#include "ultimate_common_lib.h"
#include "ultimate_dos_lib.h"
#include "ultimate_time_lib.h"
#include "ultimate_network_lib.h"
#include "core.h"
#include "fileio.h"
#include "u-time.h"

// Switching code generation to bank 0 common routine section
#pragma code(bcode1)
#pragma data(bdata1)

// Get NTP time functions
char CheckStatusTime()
{
    // Function to check UII+ status

    if (uii_status[0] != '0' || uii_status[1] != '0')
    {
        if (cfg.verbose)
        {
            cwin_console_printf(&cw, 7, "\nError getting time from NTP server.");
            print_long("\nStatus: ", 7);
            print_long(uii_status, 7);
        }
        else
        {
            spinning(25, 3, verbosecounter++);
        }
        return 1;
    }
    return 0;
}

void UNIX_epoch_to_UII_time(time_t epoch, char *settime)
{
    // Convert UNIX time epoch to UII readable time format into settime[6]
    // (caller's buffer: the old version returned a pointer to a local array).
    // month_days lives in cartridge ROM (bank 1), so it is read-only here:
    // February's leap day comes from leap_year_ind instead of patching it
    // (the old code wrote 29 into the ROM copy, which never took effect).
    // The date is counted year by year and month by month from 1970: the
    // old estimate-and-correct year calculation was a day off in late
    // December of leap years.

    static const char month_days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

    char ntp_hour, ntp_minute, ntp_second, ntp_month;
    char leap_year_ind;
    unsigned ntp_year, days, year_days, month_length;

    // Adjust for timezone
    epoch += cfg.secondsfromutc;

    // Calculate time
    ntp_second = epoch % 60;
    epoch /= 60;
    ntp_minute = epoch % 60;
    epoch /= 60;
    ntp_hour = epoch % 24;
    epoch /= 24;

    // Calculate date: days since 1 January 1970
    days = epoch;
    ntp_year = 1970;
    for (;;)
    {
        leap_year_ind = ((ntp_year & 3) == 0 && (ntp_year % 100 != 0 || ntp_year % 400 == 0)) ? 1 : 0;
        year_days = 365 + leap_year_ind;
        if (days < year_days)
            break;
        days -= year_days;
        ntp_year++;
    }

    // Month (0-based here) and day of the month
    ntp_month = 0;
    for (;;)
    {
        month_length = month_days[ntp_month];
        if (ntp_month == 1)
            month_length += leap_year_ind;
        if (days < month_length)
            break;
        days -= month_length;
        ntp_month++;
    }

    // Build UII time
    settime[0] = ntp_year - 1900;
    settime[1] = ntp_month + 1;
    settime[2] = days + 1;
    settime[3] = ntp_hour;
    settime[4] = ntp_minute;
    settime[5] = ntp_second;
}

static char ntp_from_host(const char *host)
// Get the time from one NTP server and set the Ultimate's clock with it.
// Input:  host - NTP server hostname
// Output: 1 when the server answered (the clock was set), 0 when it did not
{
    char attempt = 1;
    char answered = 0;
    unsigned received;
    char clock;
    char fullcmd[] = {0x00, NET_CMD_SOCKET_WRITE, 0x00,
                      0x1b, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    char socket = 0;
    time_t t;
    char settime[6];

    if (cfg.verbose)
    {
        cwin_console_printf(&cw, 7, "\nConnecting to: %s", host);
    }
    else
    {
        spinning(25, 3, verbosecounter++);
    }

    socket = uii_udpconnect((char *)host, 123); // https://github.com/markusC64/1541ultimate2/blob/master/software/io/network/network_target.cc
    if (CheckStatusTime())
    {
        uii_socketclose(socket);
        return 0;
    }

    if (cfg.verbose)
    {
        cwin_console_printf(&cw, 7, "\nSending NTP request");
    }
    else
    {
        spinning(25, 3, verbosecounter++);
    }

    fullcmd[2] = socket;
    uii_settarget(TARGET_NETWORK);
    uii_sendcommand(fullcmd, 51); // 3 + sizeof( ntp_packet ));
    uii_readstatus();
    uii_accept();
    if (CheckStatusTime())
    {
        uii_socketclose(socket);
        return 0;
    }

    // Do maximum of 4 attempts at receiving data
    do
    {
        // Add delay of a second to avoid time to wait on response being too short
        delay(1);
        // Print attempt number
        if (cfg.verbose)
        {
            cwin_console_printf(&cw, 7, "\nReading result attempt %d", attempt);
        }
        else
        {
            spinning(25, 3, verbosecounter++);
        }

        // Try to read incoming data
        received = uii_socketread(socket, 50); // 2 + sizeof( ntp_packet ));

        // If a whole NTP packet is received, end loop. Else do new attempt
        // till counter = 5
        if (UII_SUCCESS && received >= 48 && received <= 50)
        {
            answered = 1;
            attempt = 5;
        }
        else
        {
            attempt++;
        }

    } while (attempt < 5);

    if (!answered)
    {
        CheckStatusTime(); // reports the error, if there is one
        uii_socketclose(socket);
        return 0;
    }

    // Convert time received to UCI format
    t = uii_data[37] | (((unsigned long)uii_data[36]) << 8) | (((unsigned long)uii_data[35]) << 16) | (((unsigned long)uii_data[34]) << 24);
    t -= NTP_TIMESTAMP_DELTA;

    // Close socket
    uii_socketclose(socket);

    // Print time received and parse to UII+ format
    if (cfg.verbose)
    {
        cwin_console_printf(&cw, 7, "\nUnix epoch %lu", t);
    }
    else
    {
        spinning(25, 3, verbosecounter++);
    }

    // Set UII+ RTC clock
    UNIX_epoch_to_UII_time(t, settime);
    uii_set_time(settime);

    if (cfg.verbose)
    {
        cwin_console_printf(&cw, 7, "\nStatus: %s", uii_status);
    }
    else
    {
        spinning(25, 3, verbosecounter++);
    }

    uii_get_time();

    if (cfg.verbose)
    {
        cwin_console_printf(&cw, 7, "\nRTC clock set to %s", uii_data);
    }
    else
    {
        spinning(25, 3, verbosecounter++);
    }
    return 1;
}

void get_ntp_time()
// Get the time from the NTP servers in turn (empty ones are skipped) until
// one answers, and set the Ultimate's clock. Three servers as in DMBoot v5.
{
    char *hosts[NTP_SERVERS];
    char x;

    hosts[0] = cfg.host;
    hosts[1] = cfg.host2;
    hosts[2] = cfg.host3;

    if (cfg.verbose)
    {
        cwin_console_printf(&cw, 7, "\nUpdating UII+ time from NTP Server.");
    }
    else
    {
        spinning(25, 3, verbosecounter++);
    }

    uii_get_time();

    if (cfg.verbose)
    {
        cwin_console_printf(&cw, 7, "\nUltimate datetime: %s", uii_data);
    }

    for (x = 0; x < NTP_SERVERS; x++)
    {
        if (hosts[x][0] && ntp_from_host(hosts[x]))
        {
            return;
        }
    }

    if (cfg.verbose)
    {
        cwin_console_printf(&cw, 7, "\nNo time server answered.");
    }
}

void time_main()
{
    if (cfg.timeon == 1)
    {
        get_ntp_time();
    }
}

// Config functions
char getcolor(char option)
// Function to get color from config struct
// Input: option 1-9
{
    switch (option)
    {
    case 1:
        return cfg.colors.header1;
        break;

    case 2:
        return cfg.colors.header2;
        break;

    case 3:
        return cfg.colors.text;
        break;

    case 4:
        return cfg.colors.text_input;
        break;

    case 5:
        return cfg.colors.key;
        break;

    case 6:
        return cfg.colors.diritem_normal;
        break;

    case 7:
        return cfg.colors.diritem_select;
        break;

    case 8:
        return cfg.colors.error;
        break;

    case 9:
        return cfg.colors.ok;
        break;

    case 10:
        return cfg.colors.background;
        break;

    case 11:
        return cfg.colors.border;
        break;

    default:
        return 0;
        break;
    }
}

void pushcolor(char option, char color)
// Function to push color to config struct
// Input: option 1-9
{
    switch (option)
    {
    case 1:
        cfg.colors.header1 = color;
        break;

    case 2:
        cfg.colors.header2 = color;
        break;

    case 3:
        cfg.colors.text = color;
        break;

    case 4:
        cfg.colors.text_input = color;
        break;

    case 5:
        cfg.colors.key = color;
        break;

    case 6:
        cfg.colors.diritem_normal = color;
        break;

    case 7:
        cfg.colors.diritem_select = color;
        break;

    case 8:
        cfg.colors.error = color;
        break;

    case 9:
        cfg.colors.ok = color;
        break;

    case 10:
        cfg.colors.background = color;
        vic.color_back = color;
        break;

    case 11:
        cfg.colors.border = color;
        vic.color_border = color;
        break;

    default:
        break;
    }
}

char editcolors()
// Function to edit colour scheme
// Output: returns 1 if changes made, else 0
{
    char changesmade = 0;
    char key = 0;
    char x;
    char option = 1;
    char color;
    struct ColorPalette original = cfg.colors; // For undo: other unsaved config changes are kept
    char setting[11][16] = {"Header line 1  ", "Header line 2  ", "Normal text    ", "Text input     ",
                           "Key text       ", "Dir item normal", "Dir item select", "Error text     ", "OK text        ",
                           "Background     ", "Border         "};

    do
    {
        color = getcolor(option);

        cwin_clear(&cw);
        headertext("Edit colour scheme.", 1);

        cwin_cursor_move(&cw, 0, 3);
        cwin_putat_string(&cw, 0, 3, "Current colour scheme:", cfg.colors.text);

        for (x = 0; x < 11; x++)
        {
            sprintf(linebuffer, "%s: %2u", setting[x], getcolor(x + 1));

            if (option == x + 1)
            {
                cwin_putat_string_reverse(&cw, 0, 5 + x, linebuffer, cfg.colors.diritem_select);
            }
            else
            {
                cwin_putat_string(&cw, 0, 5 + x, linebuffer, cfg.colors.diritem_normal);
            }

            cwin_fill_rect_raw(&cw, 30, 5 + x, 4, 1, SC_REVSPACE, getcolor(x + 1));
        }

        cwin_putat_string_reverse(&cw, 0, 18, " CURS UP/DOWN    ", cfg.colors.key);
        cwin_putat_string(&cw, 18, 18, "Move up and down", cfg.colors.text);

        cwin_putat_string_reverse(&cw, 0, 19, " CURS LEFT/RIGHT ", cfg.colors.key);
        cwin_putat_string(&cw, 18, 19, "Incr/Decr colour", cfg.colors.text);

        cwin_putat_string_reverse(&cw, 0, 20, " DEL ", cfg.colors.key);
        cwin_putat_string(&cw, 18, 20, "Undo change", cfg.colors.text);

        cwin_putat_string_reverse(&cw, 0, 21, " F7 ", cfg.colors.key);
        cwin_putat_string(&cw, 18, 21, "Back to main menu", cfg.colors.text);

        do
        {
            key = cwin_getch();
        } while (key != CH_CURS_DOWN && key != CH_CURS_UP && key != CH_CURS_LEFT && key != CH_CURS_RIGHT && key != CH_DEL && key != CH_F7);

        switch (key)
        {
        case CH_CURS_DOWN:
            if (option < 11)
            {
                option++;
            }
            else
            {
                option = 1;
            }
            break;

        case CH_CURS_UP:
            if (option > 1)
            {
                option--;
            }
            else
            {
                option = 11;
            }
            break;

        case CH_CURS_LEFT:
            if (color > 0)
            {
                pushcolor(option, color - 1);
                changesmade = 1;
            }
            break;

        case CH_CURS_RIGHT:
            if (color < 15)
            {
                pushcolor(option, color + 1);
                changesmade = 1;
            }
            break;

        case CH_DEL:
            cfg.colors = original;
            vic.color_back = cfg.colors.background;
            vic.color_border = cfg.colors.border;
            changesmade = 0;
            break;

        default:
            break;
        }

    } while (key != CH_F7);

    return changesmade;
}

static const char *const verbosenames[VERBOSE_OPTIONS] = {"Silent", "Show messages", "Show messages + wait"};

void edittimeconfig()
// Function to edit time and colour scheme configuration
{
    char changesmade = 0;
    char key;
    char offsetinput[12]; // "%ld" of a long: up to 11 characters plus terminator
    char *ptrend;
    char hostbuf[38];
    char hostedit[MAXHOSTLENGTH];
    char *hosts[NTP_SERVERS];
    char x;

    hosts[0] = cfg.host;
    hosts[1] = cfg.host2;
    hosts[2] = cfg.host3;

    do
    {
        cwin_clear(&cw);
        headertext("Configuration tool.", 1);

        cwin_cursor_move(&cw, 0, 2);
        cwin_console_printf(&cw, cfg.colors.text, "\nCurrent configuration settings:\n");
        cwin_console_printf(&cw, cfg.colors.text, "NTP time update settings:\n");
        cwin_console_printf(&cw, cfg.colors.text, "- Update on boot toggle: %s\n", (cfg.timeon == 0) ? "Off" : "On");
        cwin_console_printf(&cw, cfg.colors.text, "- Offset to UTC in seconds: %ld\n", cfg.secondsfromutc);
        cwin_console_printf(&cw, cfg.colors.text, "- NTP servers (empty = off):\n");
        for (x = 0; x < NTP_SERVERS; x++)
        {
          // 2 + 37 characters: a full 40-character line would wrap and push
          // the rest of the screen down
          strncpy(hostbuf, hosts[x], 37);
          hostbuf[37] = 0;
          cwin_console_printf(&cw, cfg.colors.text, "%u %s\n", x + 1, hostbuf[0] ? hostbuf : "-");
        }
        cwin_console_printf(&cw, cfg.colors.text, "Start-up: %s\n", verbosenames[(cfg.verbose < VERBOSE_OPTIONS) ? cfg.verbose : VERBOSE_ON]);
        cwin_console_printf(&cw, cfg.colors.text, "Auto-boot timeout: %s\n", timeoutlist[cfg.timeoutidx]);
        cwin_console_printf(&cw, cfg.colors.text, "SoftIEC root partition (fw 3.15+): %s\n", (cfg.iec_root_partition == 0) ? "Off" : "On");
        cwin_console_printf(&cw, cfg.colors.text, "Program .cfg files (fw 3.15+): %s\n", (cfg.apply_cfg == 0) ? "Off" : "On");

        cwin_putat_string(&cw, 0, 15, "Make your choice:", cfg.colors.text);

        cwin_putat_string_reverse(&cw, 0, 16, " F1 ", cfg.colors.key);
        cwin_putat_string(&cw, 5, 16, "Toggle time synch on/off", cfg.colors.text);

        cwin_putat_string_reverse(&cw, 0, 17, " F2 ", cfg.colors.key);
        cwin_putat_string(&cw, 5, 17, "Cycle start-up messages", cfg.colors.text);

        cwin_putat_string_reverse(&cw, 0, 18, " F3 ", cfg.colors.key);
        cwin_putat_string(&cw, 5, 18, "Edit time offset to UTC", cfg.colors.text);

        cwin_putat_string_reverse(&cw, 0, 19, " F4 ", cfg.colors.key);
        cwin_putat_string(&cw, 5, 19, "Cycle auto-boot timeout", cfg.colors.text);

        cwin_putat_string_reverse(&cw, 0, 20, " F5 ", cfg.colors.key);
        cwin_putat_string(&cw, 5, 20, "Edit NTP servers", cfg.colors.text);

        cwin_putat_string_reverse(&cw, 0, 21, " F6 ", cfg.colors.key);
        cwin_putat_string(&cw, 5, 21, "Edit colour scheme", cfg.colors.text);

        cwin_putat_string_reverse(&cw, 0, 22, " F8 ", cfg.colors.key);
        cwin_putat_string(&cw, 5, 22, "Toggle SoftIEC root part.", cfg.colors.text);

        cwin_putat_string_reverse(&cw, 0, 23, " F7 ", cfg.colors.key);
        cwin_putat_string(&cw, 5, 23, "Back to main menu", cfg.colors.text);

        // All F keys are taken: C toggles the program settings files
        cwin_putat_string_reverse(&cw, 0, 24, "  C ", cfg.colors.key);
        cwin_putat_string(&cw, 5, 24, "Toggle program .cfg files", cfg.colors.text);

        do
        {
            key = cwin_getch();
        } while (key != CH_F1 && key != CH_F2 && key != CH_F3 && key != CH_F4 && key != CH_F5 && key != CH_F6 && key != CH_F7 && key != CH_F8 && key != 67);

        switch (key)
        {
        case CH_F1:
            cfg.timeon = (cfg.timeon == 0) ? 1 : 0;
            changesmade = 1;
            break;

        case CH_F2:
            // Silent, messages, messages + wait (as in DMBoot v5)
            cfg.verbose = (cfg.verbose + 1 < VERBOSE_OPTIONS) ? cfg.verbose + 1 : VERBOSE_SILENT;
            changesmade = 1;
            break;

        case CH_F3:
            sprintf(offsetinput, "%ld", cfg.secondsfromutc);
            cwin_fill_rect_raw(&cw, 0, 23, 40, 2, SC_SPACE, cfg.colors.text);
            cwin_putat_string(&cw, 0, 23, "Input time offset to UTC:", cfg.colors.text);
            if (textInput(0, 24, 11, offsetinput, sizeof(offsetinput), 0) >= 0) // STOP keeps it
            {
                cfg.secondsfromutc = strtol(offsetinput, &ptrend, 10);
                changesmade = 1;
            }
            break;

        case CH_F4:
            cfg.timeoutidx++;
            if (cfg.timeoutidx > 4)
            {
                cfg.timeoutidx = 0;
            }
            changesmade = 1;
            break;

        case CH_F5:
            // The three servers in turn; STOP keeps a server as it was
            for (x = 0; x < NTP_SERVERS; x++)
            {
                cwin_fill_rect_raw(&cw, 0, 23, 40, 2, SC_SPACE, cfg.colors.text);
                sprintf(linebuffer, "Server %u, empty = off, STOP = keep:", x + 1);
                cwin_putat_string(&cw, 0, 23, linebuffer, cfg.colors.text);
                // Edit a copy: textInput() edits in place, also when aborted
                strcpy(hostedit, hosts[x]);
                if (textInput(0, 24, 40, hostedit, sizeof(hostedit), 0) >= 0)
                {
                    strcpy(hosts[x], hostedit);
                    changesmade = 1;
                }
            }
            break;

        case CH_F6:
            changesmade |= editcolors();
            break;

        case 67: // C
            // Apply <program>.cfg/.usr when booting a slot (GitHub #22)
            cfg.apply_cfg = (cfg.apply_cfg == 0) ? 1 : 0;
            changesmade = 1;
            break;

        case CH_F8:
            // No delete-on-toggle-off here: uii_del_partition() (firmware's
            // SOFTIEC_CMD_DEL_PARTITION) does not actually remove the
            // partition from the live table in practice, confirmed on real
            // hardware even from a clean power-cycle state (a firmware-side
            // issue, not something fixable from here). Since the partition
            // was never persisted to flash in the first place -- it's gone
            // on the next power cycle regardless (see the note below) --
            // there is nothing useful this toggle could do about it anyway.
            cfg.iec_root_partition = (cfg.iec_root_partition == 0) ? 1 : 0;
            changesmade = 1;
            break;

        default:
            break;
        }
    } while (key != CH_F7);

    if (changesmade == 1)
    {
        fc3_callret(3, writeconfigfile, 1);
    }
}