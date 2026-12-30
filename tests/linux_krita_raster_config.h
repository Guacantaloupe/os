#ifndef LINUX_KRITA_RASTER_CONFIG_H
#define LINUX_KRITA_RASTER_CONFIG_H

/*
 * Ensure the Krita A2 software-rendering workaround:
 *   kritadisplayrc [General] OpenGLRenderer=none
 *   kritarc         [General] OpenGLRenderer=none
 *
 * A pre-existing legacy useOpenGL key is normalized to false but never
 * inserted.  Existing files are backed up exactly once to
 * <file>.os-raster-backup before the first rewrite.  All other lines are
 * preserved.  Returns 0 on success/no-op and -1 on failure.
 */
int krita_ensure_raster_config(const char *config_dir);

#endif
