#ifndef FILEIO__H
#define FILEIO__H

#include "defines.h"

void get_slot_from_reu(char number);
void save_slot_to_reu(char number);
// In bank 3: call with fc3_call(3, f), or fc3_callret(3, f, 1) from bank 1
void write_slotsfile(void);
void read_slotsfile(void);
void read_slotsfile_verbose(void);
void writeconfigfile(void);
void readconfigfile(void);

void CheckStatus(const char *message);
char read_status_ok(void);
char resolve_storage_path(void);
void load_reu_with_reroute(char *path, char *reu_image, char reusize);

#pragma compile("fileio.c")

#endif