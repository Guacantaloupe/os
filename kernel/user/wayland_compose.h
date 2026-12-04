#ifndef OS_WAYLAND_COMPOSE_H
#define OS_WAYLAND_COMPOSE_H

static inline const char *os_wayland_compose_lookup(char first,
                                                     char second) {
    static const struct {
        char first;
        char second;
        const char *result;
    } pairs[] = {
        {'\'', 'a', "\xC3\xA1"}, {'\'', 'e', "\xC3\xA9"},
        {'\'', 'i', "\xC3\xAD"}, {'\'', 'o', "\xC3\xB3"},
        {'\'', 'u', "\xC3\xBA"}, {'\'', 'y', "\xC3\xBD"},
        {'\'', 'A', "\xC3\x81"}, {'\'', 'E', "\xC3\x89"},
        {'\'', 'I', "\xC3\x8D"}, {'\'', 'O', "\xC3\x93"},
        {'\'', 'U', "\xC3\x9A"}, {'\'', 'Y', "\xC3\x9D"},
        {'`', 'a', "\xC3\xA0"}, {'`', 'e', "\xC3\xA8"},
        {'`', 'i', "\xC3\xAC"}, {'`', 'o', "\xC3\xB2"},
        {'`', 'u', "\xC3\xB9"}, {'`', 'A', "\xC3\x80"},
        {'`', 'E', "\xC3\x88"}, {'`', 'I', "\xC3\x8C"},
        {'`', 'O', "\xC3\x92"}, {'`', 'U', "\xC3\x99"},
        {'^', 'a', "\xC3\xA2"}, {'^', 'e', "\xC3\xAA"},
        {'^', 'i', "\xC3\xAE"}, {'^', 'o', "\xC3\xB4"},
        {'^', 'u', "\xC3\xBB"}, {'^', 'A', "\xC3\x82"},
        {'^', 'E', "\xC3\x8A"}, {'^', 'I', "\xC3\x8E"},
        {'^', 'O', "\xC3\x94"}, {'^', 'U', "\xC3\x9B"},
        {'"', 'a', "\xC3\xA4"}, {'"', 'e', "\xC3\xAB"},
        {'"', 'i', "\xC3\xAF"}, {'"', 'o', "\xC3\xB6"},
        {'"', 'u', "\xC3\xBC"}, {'"', 'y', "\xC3\xBF"},
        {'"', 'A', "\xC3\x84"}, {'"', 'E', "\xC3\x8B"},
        {'"', 'I', "\xC3\x8F"}, {'"', 'O', "\xC3\x96"},
        {'"', 'U', "\xC3\x9C"}, {'~', 'n', "\xC3\xB1"},
        {'~', 'N', "\xC3\x91"}, {'~', 'a', "\xC3\xA3"},
        {'~', 'A', "\xC3\x83"}, {'~', 'o', "\xC3\xB5"},
        {'~', 'O', "\xC3\x95"}, {',', 'c', "\xC3\xA7"},
        {',', 'C', "\xC3\x87"}, {'o', 'a', "\xC3\xA5"},
        {'o', 'A', "\xC3\x85"}, {'a', 'e', "\xC3\xA6"},
        {'A', 'E', "\xC3\x86"}, {'o', 'e', "\xC5\x93"},
        {'O', 'E', "\xC5\x92"}, {'<', '<', "\xC2\xAB"},
        {'>', '>', "\xC2\xBB"}, {'-', '>', "\xE2\x86\x92"},
        {'<', '-', "\xE2\x86\x90"}, {'=', 'C', "\xE2\x82\xAC"},
        {'1', '2', "\xC2\xBD"}, {'1', '4', "\xC2\xBC"},
        {'3', '4', "\xC2\xBE"},
    };
    for (unsigned int i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
        if (pairs[i].first == first && pairs[i].second == second)
            return pairs[i].result;
    return 0;
}

#endif
