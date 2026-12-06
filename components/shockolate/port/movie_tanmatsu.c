// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Opens a cutscene with one copy of the movie in memory instead of two.
//
// Upstream's AfilePrepareRes() (Libraries/AFILE/Source/movie.c) loads the
// whole movie resource through the resource cache, and then copies it into
// a buffer of its own for the movie player. The intro at 640x480 is
// SVGAINTR.RES, 14.4 MB, so that needs 29 MB at once, more than the PSRAM
// that is free. This version reads the resource from the card straight into
// the player's buffer (linked with -Wl,--wrap=AfilePrepareRes). The player
// frees that buffer with free() when the movie ends (AmovReadClose() in
// amov.c), as before.

#include <stdlib.h>

#include "afile.h"
#include "res.h"
#include "resformat.h"
#include "lg.h"

int32_t __real_AfilePrepareRes(Id id, Afile *afile);

int32_t __wrap_AfilePrepareRes(Id id, Afile *afile) {
    if (!ResCheckId(id)) {
        return -1;
    }
    ResDesc *prd = RESDESC(id);
    if (prd->ptr != NULL) {
        // Already in memory: upstream's copy costs nothing extra to load.
        return __real_AfilePrepareRes(id, afile);
    }

    size_t size = prd->fsize;
    MFILE *mf = malloc(sizeof(MFILE));
    uint8_t *data = malloc(size);
    if (mf == NULL || data == NULL) {
        ERROR("%s: no memory for movie $%x (%u bytes)", __FUNCTION__, id, (unsigned)size);
        free(mf);
        free(data);
        return -1;
    }
    if (ResExtract(id, FORMAT_RAW, data) == NULL) {
        free(mf);
        free(data);
        return -1;
    }
    mf->p = data;
    mf->size = size;
    mf->pos = 0;
    return AfileOpen(afile, mf, AFILE_MOV);
}
