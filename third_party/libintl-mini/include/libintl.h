#ifndef LIBINTL_H
#define LIBINTL_H

/*
 * Minimal libintl compatibility subset for the OS Linux ABI.
 *
 * The initial KDE runtime is English-only, so message lookups return their
 * original strings. The API surface matches what KI18n's translation catalog
 * layer requires; it can later be replaced by a full GNU gettext build.
 */

#ifdef __cplusplus
extern "C" {
#endif

#define LIBINTL_VERSION "0.26"
#define LIBINTL_VERSION_MAJOR 0
#define LIBINTL_VERSION_MINOR 26
#define LIBINTL_VERSION_PATCH 0

char *gettext(const char *msgid);
char *dgettext(const char *domainname, const char *msgid);
char *dcgettext(const char *domainname, const char *msgid, int category);
char *ngettext(const char *msgid, const char *msgid_plural,
               unsigned long n);
char *dngettext(const char *domainname, const char *msgid,
                const char *msgid_plural, unsigned long n);
char *dcngettext(const char *domainname, const char *msgid,
                 const char *msgid_plural, unsigned long n, int category);
char *textdomain(const char *domainname);
char *bindtextdomain(const char *domainname, const char *dirname);
char *bind_textdomain_codeset(const char *domainname, const char *codeset);

#ifdef __cplusplus
}
#endif

#endif /* LIBINTL_H */
