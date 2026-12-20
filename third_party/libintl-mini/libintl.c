#include <libintl.h>

/*
 * libintl's gettext-compatible global reload counter. KI18n references it
 * when its configure check finds the symbol; keeping it defined makes the
 * catalog path behave like a normal GNU libintl build with no catalogs loaded.
 */
int _nl_msg_cat_cntr;

static const char *current_domain = "messages";

char *gettext(const char *msgid)
{
    return (char *)msgid;
}

char *dgettext(const char *domainname, const char *msgid)
{
    (void)domainname;
    return (char *)msgid;
}

char *dcgettext(const char *domainname, const char *msgid, int category)
{
    (void)domainname;
    (void)category;
    return (char *)msgid;
}

char *ngettext(const char *msgid, const char *msgid_plural, unsigned long n)
{
    return (char *)(n == 1UL ? msgid : msgid_plural);
}

char *dngettext(const char *domainname, const char *msgid,
                const char *msgid_plural, unsigned long n)
{
    (void)domainname;
    return (char *)(n == 1UL ? msgid : msgid_plural);
}

char *dcngettext(const char *domainname, const char *msgid,
                 const char *msgid_plural, unsigned long n, int category)
{
    (void)domainname;
    (void)category;
    return (char *)(n == 1UL ? msgid : msgid_plural);
}

char *textdomain(const char *domainname)
{
    if (domainname)
        current_domain = domainname;
    return (char *)current_domain;
}

char *bindtextdomain(const char *domainname, const char *dirname)
{
    (void)domainname;
    return (char *)dirname;
}

char *bind_textdomain_codeset(const char *domainname, const char *codeset)
{
    (void)domainname;
    return (char *)codeset;
}
