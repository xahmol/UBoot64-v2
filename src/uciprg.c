// UBoot64 v2:
// Boot menu for C64 Ultimate enabled devices
// Written in 2023 (v1), 2026 (v2) by Xander Mol
// https://github.com/xahmol/UBoot64-v2
// https://www.idreamtin8bits.com/
//
// Slots that start a program from an Ultimate path (UCI mode, slot flag
// COMMAND_UCIPRG): the file is loaded into the REU here, and fc3_exit()
// (include/fc3.c, resident at $C000) copies it into C64 memory after the
// BASIC cold start, then RUN is typed. Without a drive or the IEC bus, so
// on every Ultimate. Cartridge bank 3, called from runbootfrommenu()
// (bank 1) with fc3_callret().
//
// The code can be used freely as long as you retain
// a notice describing original source and author.
//
// THE PROGRAMS ARE DISTRIBUTED IN THE HOPE THAT THEY WILL BE USEFUL,
// BUT WITHOUT ANY WARRANTY. USE THEM AT YOUR OWN RISK!

#include <c64/charwin.h>
#include <petscii.h> // charmap: string literals in PETSCII, as in the other modules
#include <stdio.h>
#include <string.h>
#include "defines.h"
#include "fc3.h"
#include "ultimate_common_lib.h"
#include "ultimate_dos_lib.h"
#include "ultimate_http_lib.h"
#include "core.h"
#include "uciprg.h"
#include "convert.h"
#include "fileio.h"

#pragma code(bcode3)
#pragma data(bdata3)

extern int reudetected;
void DoDemoMode();


static char uciprg_fail(const char *msg)
// Report why a UCI-mode program can't be started; waits for a key
// Output: 0
{
    cwin_console_printf(&cw, cfg.colors.error, "%s\n", msg);
    print_long("Status: ", cfg.colors.text);
    print_long(uii_status, cfg.colors.text);
    print_long("\nPress a key.", cfg.colors.text);
    cwin_getch();
    return 0;
}

static char uciprg_stage(void)
// Load the slot's program (Slot.path + Slot.file, an Ultimate path in
// ASCII) into the REU, and set the parameters for fc3_exit(), which copies
// it into C64 memory after the BASIC cold start. Staged in the last 64 KB
// of the REU, so a REU preload image of the slot (loaded before this)
// stays intact unless it fills the whole REU. Loaded at $0801 as a plain
// LOAD would, or at its own address with ",1"; anywhere from $0800 up
// (the copy runs in all-RAM mode from the cassette buffer, see fc3.c).
// Output: 1 = staged, 0 = error (reported)
{
    long lsize;
    unsigned long size;
    unsigned long reuaddr;
    unsigned dest;
    unsigned len;
    char header[2];

    if (reudetected < 2)
    {
        return uciprg_fail("Needs a REU of 128 KB or more.");
    }
    reuaddr = ((unsigned long)reudetected << 16) - 0x10000UL;
    if ((Slot.command & COMMAND_REU) && (0x20000UL << Slot.reusize) > reuaddr)
    {
        return uciprg_fail("The REU image fills the REU:\nno room to load the program.");
    }

    // Through the UCI into the REU (reu_read_file(), src/convert.c): a
    // program including its 2-byte load address is at most 64 KB, the size
    // of the staging area
    asc2pet_path(linebuffer, Slot.file, sizeof(linebuffer)); // ASCII name
    cwin_console_printf(&cw, cfg.colors.text, "Loading %s.\n", linebuffer);
    lsize = reu_read_file(Slot.path, Slot.file, reuaddr, 0x10000UL);
    if (lsize < 0)
    {
        return uciprg_fail("Program not found or too large.");
    }
    size = (unsigned long)lsize;
    if (size < 3)
    {
        return uciprg_fail("Not a program file (size).");
    }

    uboot_reu_load(reuaddr, header, 2);
    dest = (Slot.runboot & EXEC_COMMA1) ? (header[0] | ((unsigned)header[1] << 8)) : 0x0801;
    len = (unsigned)(size - 2);
    if ((unsigned long)dest + len > 0x10000UL)
    {
        return uciprg_fail("Program doesn't fit in memory.");
    }
    if (dest < 0x0800)
    {
        // The finishing stub ($033C), the keyboard buffer and the screen
        // line with RUN are below $0800
        return uciprg_fail("Programs below $0800 can't be\nstarted this way.");
    }

    uciprg_dma[0] = dest & 0xff;
    uciprg_dma[1] = dest >> 8;
    uciprg_dma[2] = (reuaddr + 2) & 0xff;
    uciprg_dma[3] = ((reuaddr + 2) >> 8) & 0xff;
    uciprg_dma[4] = ((reuaddr + 2) >> 16) & 0xff;
    uciprg_dma[5] = len & 0xff;
    uciprg_dma[6] = len >> 8;
    uciprg_stub[14] = (dest + len) & 0xff;  // lda #<end
    uciprg_stub[20] = (dest + len) >> 8;    // lda #>end
    uciprg_stub[25] = (dest == 0x0801) ? 0x20 : 0x2c; // jsr LINKPRG, or bit as a no-op
    uciprg_go = 1;
    return 1;
}

static void uciprg_execute(void)
// Start the staged program: as execute() for a drive, but instead of
// typing LOAD, fc3_exit() copies the program from the REU; then RUN is
// typed (the slot's own BASIC command first, if any)
{
    unsigned pos = 2;
    char numberenter = 2;
    char x;

    if (Slot.runboot & EXEC_DEMO)
    {
        DoDemoMode();
    }
    execute_commands[0] = 0x0d;
    execute_commands[1] = 0x0d;
    if (Slot.cmd[0])
    {
        strncpy(execute_commands + pos, Slot.cmd, 80);
        pos += strlen(Slot.cmd);
        execute_commands[pos++] = 0x0d;
        numberenter++;
    }
    sprintf(execute_commands + pos, "run%c", 0);
    for (x = 0; x < numberenter; x++)
    {
        execute_keys[x] = 0x0d;
    }
    execute_keys[x] = 0;
    fc3_exit();
}

void uciprg_boot(void)
// Start the slot's program from its Ultimate path. Returns only on an
// error (reported; the caller goes back to the menu).
{
    if (uciprg_stage())
    {
        uciprg_execute();
    }
}

// ASCII texts for the web request (petscii.h's charmap would swap the case)
#pragma charmap(97, 97, 26)
#pragma charmap(65, 65, 26)
static const char crt_url[] = "http://127.0.0.1/v1/runners:run_crt?file=";
static const char crt_magic[] = "C64 CARTRIDGE   ";
static const char hexdigits[] = "0123456789ABCDEF";
#pragma charmap(97, 65, 26)
#pragma charmap(65, 97, 26)

static char *url_append(char *to, const char *end, const char *from)
// Add a path to a URL, with every character that isn't a letter, a digit or
// one of -./_ as %xx
// Input:  to - end of the URL so far; end - last place in the buffer
//         from - ASCII text
// Output: the new end, or 0 when it doesn't fit
{
    char c;

    while (to && (c = *from++))
    {
        if (to + 3 > end)
        {
            return 0;
        }
        if ((c >= 0x2d && c <= 0x39) || (c >= 0x41 && c <= 0x5a) || c == 0x5f || (c >= 0x61 && c <= 0x7a))
        {
            *to++ = c;
        }
        else
        {
            *to++ = 0x25; // '%'
            *to++ = hexdigits[c >> 4];
            *to++ = hexdigits[c & 15];
        }
        *to = 0;
    }
    return to;
}

void ucicrt_boot(void)
// Start the slot's cartridge file (.crt) from its Ultimate path (GitHub
// #26). The C64 can't do that itself: it asks the Ultimate's own REST API,
// through the UCI's HTTP target (firmware 3.15+):
// PUT /v1/runners:run_crt?file=<path>. No setting is changed and nothing
// is copied to flash. The machine restarts with that cartridge, so this
// returns only on an error (reported; the caller goes back to the menu).
{
    char *end = uii_data + DATA_QUEUE_SZ; // The URL is built in uii_data; the library copies it
    char *url;
    char handle;
    char x;
    int code;

    asc2pet_path(linebuffer, Slot.file, sizeof(linebuffer)); // ASCII name
    cwin_console_printf(&cw, cfg.colors.text, "\nStarting %s.\n", linebuffer);

    uii_http_identify();
    if (!UII_HTTP_OK)
    {
        uciprg_fail("This firmware can't start cartridge\nfiles for UBoot64 (3.15 or later can).");
        return;
    }

    // A missing file (or USB stick) or one that is no cartridge must show
    // here: the firmware overwrites this ROM before it checks the file
    // (crt_request())
    uii_change_dir(Slot.path);
    if (UII_SUCCESS)
    {
        uii_open_file(0x01, Slot.file);
    }
    if (!UII_SUCCESS)
    {
        uciprg_fail("Cartridge file not found.");
        return;
    }
    uii_read_file(sizeof(crt_magic) - 1);
    x = uii_readdata();
    if (!read_status_ok() || x < sizeof(crt_magic) - 1 || memcmp(uii_data, crt_magic, sizeof(crt_magic) - 1) != 0)
    {
        uii_close_file();
        uciprg_fail("This is not a cartridge file.");
        return;
    }
    uii_close_file();

    strcpy(uii_data, crt_url);
    url = url_append(uii_data + strlen(uii_data), end, Slot.path);
    url = url_append(url, end, Slot.file);
    if (!url)
    {
        uii_status[0] = 0;
        uciprg_fail("The path of the file is too long.");
        return;
    }
    handle = uii_http_header_create(HTTP_VERB_PUT, uii_data);
    if (handle == UII_HTTP_NO_HANDLE)
    {
        uciprg_fail("The web request can't be made.");
        return;
    }
    crt_request(handle);

    // Still here: refused before the file was loaded
    code = uii_http_status_code();
    uii_http_header_free(handle);
    if (code == 403)
    {
        uciprg_fail("A network password is set: UBoot64\ncan't start cartridge files then.");
    }
    else if (code == 404)
    {
        uciprg_fail("Cartridge file not found.");
    }
    else
    {
        uciprg_fail("The Ultimate's web service doesn't\nanswer. Is it on in the settings?");
    }
}
