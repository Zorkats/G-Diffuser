/* port/gdx_course_meta_view.c -- see gdx_course_meta_view.h. */

#include "gdx_course_meta_view.h"

#include "gdx_course_meta.h"
#include "gdx_course_music.h"
#include "gdx_course_splits_view.h"
#include "gdx_course_state.h"
#include "gdx_profile_state.h"
#include "port_log.h"

#include <stdio.h>
#include <string.h>

/* decomp/src/game/racer.c: the course file id of the course about to start, 1 when out holds one. */
extern int gdx_racer_course_file_id(char* out, int outCap);
/* decomp/src/game/racer.c: the ghost of the race that just finished, 1 when it was recorded to its end. */
extern int gdx_racer_last_ghost(unsigned int* raceTime, unsigned int* lapTimes, unsigned int* replayEnd,
                                unsigned int* replaySize, unsigned char* machine, unsigned char* replay,
                                int replayCap);
extern int CVarGetInteger(const char* name, int defaultValue); // libultraship consolevariablebridge.h
/* port/gdx_net_room_course.h: the creator names of a G-NET room's custom track, 1 while one is raced. */
extern int gdx_net_room_course_meta(struct GdxCourseMeta* out);

/* The meta of the raced course, empty when it has none. 0 when no course file is raced. */
static int raced_meta(char* courseId, int idCap, GdxCourseMeta* meta) {
    if (!gdx_racer_course_file_id(courseId, idCap)) {
        return 0;
    }
    if (!gdx_meta_store_get(courseId, meta)) {
        memset(meta, 0, sizeof(*meta));
    }
    return 1;
}

int gdx_meta_view_cpu_target(int raceLaps, int difficulty, int playerRecord, const unsigned int* stockTargets,
                             const int* stockStaff, int courseCount) {
    char courseId[GDX_BRANCH_COURSE_ID_MAX + 1];
    GdxCourseMeta meta;

    if (!raced_meta(courseId, sizeof(courseId), &meta)) {
        return -1;
    }
    return gdx_meta_cpu_target(&meta, raceLaps, difficulty, playerRecord, (const uint32_t*) stockTargets,
                               (const int32_t*) stockStaff, courseCount);
}

void gdx_meta_view_editor_saved(void) {
    char courseId[GDX_BRANCH_COURSE_ID_MAX + 1];
    GdxCourseMeta meta;
    int rc;

    /* Course Edit can be the first stop after boot, before any menu has loaded the stores this reads. */
    gdx_course_boot();
    if (!gdx_course_state_edit_file_id(courseId, sizeof(courseId))) {
        return;
    }
    if (!gdx_meta_store_get(courseId, &meta)) {
        memset(&meta, 0, sizeof(meta));
    }
    /* The active profile is the creator. With no profile the name fields stay as they are. Enhancements >
     * Course Edit > Keep staff time after editing decides whether the staff run survives the save. */
    gdx_meta_apply_editor_save(&meta, gdx_profile_state_active_name(),
                               CVarGetInteger("gEnhancements.CourseEdit.KeepStaffTime", 1) != 0);
    rc = gdx_meta_store_set(courseId, &meta);
    if (rc != GDX_META_OK) {
        gdx_port_logf("[meta] %s: editor save not recorded (%d)\n", courseId, rc);
        return;
    }
    if (gdx_course_state_flush() < 0) {
        gdx_port_logf("[meta] %s: state file not written, kept for the next flush\n", courseId);
    }
}

int gdx_meta_view_editor_has_author(void) {
    /* The same test gdx_meta_apply_editor_save makes before it writes a name, on the loaded profile store. */
    gdx_course_boot();
    return gdx_meta_name_ok(gdx_profile_state_active_name());
}

int gdx_meta_view_clear_staff(const char* courseId) {
    GdxCourseMeta meta;
    int rc;

    if ((courseId == NULL) || !gdx_meta_store_get(courseId, &meta) || (meta.staffTime == 0)) {
        return 0;
    }
    gdx_meta_clear_staff(&meta);
    rc = gdx_meta_store_set(courseId, &meta);
    if (rc != GDX_META_OK) {
        gdx_port_logf("[meta] %s: staff time not cleared (%d)\n", courseId, rc);
        return 0;
    }
    if (gdx_course_state_flush() < 0) {
        gdx_port_logf("[meta] %s: state file not written, kept for the next flush\n", courseId);
    }
    gdx_port_logf("[meta] %s: staff time cleared\n", courseId);
    return 1;
}

int gdx_meta_view_staff_offer(int raceLaps, int raceTime) {
    char courseId[GDX_BRANCH_COURSE_ID_MAX + 1];
    GdxCourseMeta meta;

    if ((raceTime <= 0) || !raced_meta(courseId, sizeof(courseId), &meta)) {
        return 0;
    }
    return gdx_meta_staff_offer(&meta, raceLaps, (uint32_t) raceTime);
}

/* The finished run's replay as a staff ghost, 1 when it was recorded to its end and is the run of raceTime. */
static int last_run_ghost(int raceTime, GdxStaffGhost* ghost) {
    unsigned int lapTimes[GDX_STAFF_GHOST_LAPS];
    unsigned int time = 0;
    unsigned int replayEnd = 0;
    unsigned int replaySize = 0;
    int i;

    memset(ghost, 0, sizeof(*ghost));
    if (!gdx_racer_last_ghost(&time, lapTimes, &replayEnd, &replaySize, ghost->machine, ghost->replay,
                              (int) sizeof(ghost->replay)) ||
        (time != (unsigned int) raceTime) || (replaySize > GDX_STAFF_GHOST_REPLAY_MAX)) {
        return 0;
    }
    ghost->raceTime = time;
    for (i = 0; i < GDX_STAFF_GHOST_LAPS; i++) {
        ghost->lapTimes[i] = lapTimes[i];
    }
    ghost->replayEnd = replayEnd;
    ghost->replaySize = (uint16_t) replaySize;
    return gdx_staff_ghost_validate(ghost) == GDX_STAFF_GHOST_OK;
}

int gdx_meta_view_set_staff(int raceLaps, int raceTime) {
    /* Static: a ghost is about 16 KB and a meta about 19 KB. */
    static GdxStaffGhost sGhost;
    char courseId[GDX_BRANCH_COURSE_ID_MAX + 1];
    GdxCourseMeta meta;
    GdxCourseSplits splits;
    int haveGhost = 0;
    int rc;

    if ((raceTime <= 0) || !raced_meta(courseId, sizeof(courseId), &meta) ||
        !gdx_meta_staff_offer(&meta, raceLaps, (uint32_t) raceTime)) {
        return 0;
    }
    rc = gdx_meta_set_staff(&meta, raceLaps, (uint32_t) raceTime);
    if (rc == GDX_META_OK) {
        /* The run's splits go with it, so Expert and Master CPUs can follow the creator's pace. */
        if (!gdx_splits_view_finished(raceLaps, raceTime, &splits) ||
            (gdx_meta_set_splits(&meta, &splits) != GDX_META_OK)) {
            memset(&splits, 0, sizeof(splits));
        }
        /* And its replay, raced as the STAFF ghost in Time Attack. */
        haveGhost = last_run_ghost(raceTime, &sGhost) && (gdx_meta_set_ghost(&meta, &sGhost) == GDX_META_OK);
        rc = gdx_meta_store_set(courseId, &meta);
    }
    if (rc != GDX_META_OK) {
        gdx_port_logf("[meta] %s: staff time not stored (%d)\n", courseId, rc);
        return 0;
    }
    if (gdx_course_state_flush() < 0) {
        gdx_port_logf("[meta] %s: state file not written, kept for the next flush\n", courseId);
    }
    gdx_port_logf("[meta] %s: staff time %d over %d laps, splits: %d laps, %d checkpoints, ghost: %s\n", courseId,
                  raceTime, raceLaps, splits.laps, splits.nodes, haveGhost ? "kept" : "none");
    return 1;
}

/* The meta of an Edit Cup slot's track, 0 when it has none. */
static int slot_meta(const char* trackName, GdxCourseMeta* meta) {
    char courseId[GDX_BRANCH_COURSE_ID_MAX + 1];

    return (trackName != NULL) && (trackName[0] != '\0') &&
           gdx_course_music_course_id(trackName, "CRSD", courseId, sizeof(courseId)) &&
           gdx_meta_store_get(courseId, meta);
}

int gdx_meta_view_staff_ghost_time(const char* trackName) {
    GdxCourseMeta meta;

    if (!slot_meta(trackName, &meta) || !gdx_meta_has_ghost(&meta)) {
        return -1;
    }
    return (int) meta.staffTime;
}

int gdx_meta_view_staff_ghost(const char* trackName, int* raceTime, int* lapTimes, int* replayEnd, int* replaySize,
                              unsigned char* machine, unsigned char* replay, int replayCap) {
    static GdxStaffGhost sGhost;
    GdxCourseMeta meta;
    int i;

    if ((raceTime == NULL) || (lapTimes == NULL) || (replayEnd == NULL) || (replaySize == NULL) ||
        (machine == NULL) || (replay == NULL) || !slot_meta(trackName, &meta) || !gdx_meta_get_ghost(&meta, &sGhost) ||
        ((int) sGhost.replaySize > replayCap)) {
        return 0;
    }
    *raceTime = (int) sGhost.raceTime;
    for (i = 0; i < GDX_STAFF_GHOST_LAPS; i++) {
        lapTimes[i] = (int) sGhost.lapTimes[i];
    }
    *replayEnd = (int) sGhost.replayEnd;
    *replaySize = (int) sGhost.replaySize;
    memcpy(machine, sGhost.machine, GDX_STAFF_GHOST_MACHINE_BYTES);
    memcpy(replay, sGhost.replay, sGhost.replaySize);
    return 1;
}

/* FONT_SET_4, the caption font, draws these as themselves. Anything else would show another glyph: its colon,
 * comma and parenthesis slots draw an A (sFont4CompTexInfos, decomp/src/overlays/ovl_i2/font.c). Lowercase is
 * left out: the caption fonts put kana where 'a' to 'z' land. */
static int font_char_ok(char c) {
    if (c == '\0') {
        return 0;
    }
    return ((c >= 'A') && (c <= 'Z')) || ((c >= '0') && (c <= '9')) || (strchr(" '\"&+-.", c) != NULL);
}

/* The caption form of c: uppercase, like the course names beside it, or a space when the font has no glyph. */
static char caption_char(char c) {
    if ((c >= 'a') && (c <= 'z')) {
        c = (char) (c - 'a' + 'A');
    }
    return font_char_ok(c) ? c : ' ';
}

static int append(char* out, int cap, int pos, const char* text) {
    while ((*text != '\0') && (pos < cap - 1)) {
        out[pos++] = caption_char(*text);
        text++;
    }
    out[pos] = '\0';
    return pos;
}

int gdx_meta_view_race_caption_text(const GdxCourseMeta* meta, int line, char* out, int cap) {
    int pos = 0;

    if ((out == NULL) || (cap <= 0)) {
        return 0;
    }
    out[0] = '\0';
    if ((meta == NULL) || (meta->author[0] == '\0')) {
        return 0;
    }
    /* The labels go in as written: their colon is the only one in the line, since names lose theirs, and the
     * race intro draws it from periods (Menus_DrawCourseCreatorText in decomp ovl_i3/menus.c). */
    if (line == GDX_META_RACE_LINE_AUTHOR) {
        pos = snprintf(out, (size_t) cap, "%s", "BY: ");
        pos = append(out, cap, (pos < cap) ? pos : cap - 1, meta->author);
    } else if ((line == GDX_META_RACE_LINE_EDITOR) && (meta->editedBy[0] != '\0')) {
        pos = snprintf(out, (size_t) cap, "%s", "EDITED BY: ");
        pos = append(out, cap, (pos < cap) ? pos : cap - 1, meta->editedBy);
    }
    return pos;
}

int gdx_meta_view_race_caption(int line, char* out, int cap) {
    char courseId[GDX_BRANCH_COURSE_ID_MAX + 1];
    GdxCourseMeta meta;

    if ((out == NULL) || (cap <= 0)) {
        return 0;
    }
    out[0] = '\0';
    /* A G-NET room's custom track has no course file here: its names are the ones its owner sent. */
    if (!gdx_net_room_course_meta(&meta) && !raced_meta(courseId, sizeof(courseId), &meta)) {
        return 0;
    }
    return gdx_meta_view_race_caption_text(&meta, line, out, cap);
}

int gdx_meta_view_caption(const char* trackName, int line, char* out, int cap) {
    char courseId[GDX_BRANCH_COURSE_ID_MAX + 1];
    char time[16];
    GdxCourseMeta meta;
    int pos = 0;

    if ((out == NULL) || (cap <= 0)) {
        return 0;
    }
    out[0] = '\0';
    if ((trackName == NULL) || (trackName[0] == '\0') ||
        !gdx_course_music_course_id(trackName, "CRSD", courseId, sizeof(courseId)) ||
        !gdx_meta_store_get(courseId, &meta)) {
        return 0;
    }
    if ((line == GDX_META_CAPTION_AUTHOR) || (line == GDX_META_CAPTION_AUTHOR_SIGNED)) {
        if ((meta.author[0] != '\0') && ((line == GDX_META_CAPTION_AUTHOR) || meta.hasSignature)) {
            pos = append(out, cap, pos, "BY ");
            pos = append(out, cap, pos, meta.author);
            if (line == GDX_META_CAPTION_AUTHOR_SIGNED) {
                pos = append(out, cap, pos, " - SIGNED");
            }
        }
    } else if ((line == GDX_META_CAPTION_STAFF) && (meta.staffTime != 0) &&
               (gdx_meta_format_time(meta.staffTime, time, sizeof(time)) > 0)) {
        pos = append(out, cap, pos, "STAFF ");
        pos = append(out, cap, pos, time);
        if (meta.staffLaps != GDX_META_RECORD_LAPS) {
            char laps[8];
            int n = 0;

            laps[n++] = ' ';
            if (meta.staffLaps >= 10) {
                laps[n++] = (char) ('0' + meta.staffLaps / 10);
            }
            laps[n++] = (char) ('0' + meta.staffLaps % 10);
            memcpy(laps + n, " LAPS", 6);
            pos = append(out, cap, pos, laps);
        }
    }
    return pos;
}
