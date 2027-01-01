/*
 * Minimal ar(1) replacement for FTLC static libraries.
 *
 * FTLC builds executables only and has no archive writer in the plain
 * compiler, but its linker reads ordinary ar archives of FTLC objects. This
 * tool is compiled with FTLC at CMake configure time and wired to CMAKE_AR
 * and CMAKE_RANLIB in the RFSIM_FTLC build.
 *
 * Supported usage: ftlc_ar_ar <flags> <archive> <objects...>
 *                  ftlc_ar_ar ranlib <archive>
 *
 * The archive has no symbol index; FTLC's archive reader scans every object
 * member. BSD #1/<len> extended names let object paths of any length work.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put_field(char *dst, const char *value, size_t width) {
    size_t n = strlen(value);
    if (n > width)
        n = width;
    memcpy(dst, value, n);
    memset(dst + n, ' ', width - n);
}

static const char *object_name(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    const char *base = path;
    if (slash && slash + 1 > base)
        base = slash + 1;
    if (backslash && backslash + 1 > base)
        base = backslash + 1;
    return base;
}

static int write_member(FILE *out, const char *path) {
    FILE *in = fopen(path, "rb");
    if (!in) {
        fprintf(stderr, "ftlc-ar: cannot open '%s'\n", path);
        return 0;
    }
    if (fseek(in, 0, SEEK_END) != 0) {
        fclose(in);
        fprintf(stderr, "ftlc-ar: cannot size '%s'\n", path);
        return 0;
    }
    long size = ftell(in);
    if (size < 0) {
        fclose(in);
        fprintf(stderr, "ftlc-ar: cannot size '%s'\n", path);
        return 0;
    }
    rewind(in);
    unsigned char *data = (unsigned char *)malloc((size_t)size ? (size_t)size : 1);
    if (!data) {
        fclose(in);
        fprintf(stderr, "ftlc-ar: out of memory reading '%s'\n", path);
        return 0;
    }
    if ((long)fread(data, 1, (size_t)size, in) != size) {
        free(data);
        fclose(in);
        fprintf(stderr, "ftlc-ar: cannot read '%s'\n", path);
        return 0;
    }
    fclose(in);

    const char *name = object_name(path);
    size_t name_len = strlen(name);
    char nf[32];
    snprintf(nf, sizeof nf, "#1/%lu", (unsigned long)name_len);
    unsigned long long member_size = (unsigned long long)name_len + (unsigned long long)size;

    char header[60];
    put_field(header + 0, nf, 16);
    put_field(header + 16, "0", 12);
    put_field(header + 28, "0", 6);
    put_field(header + 34, "0", 6);
    put_field(header + 40, "100644", 8);
    char size_field[32];
    snprintf(size_field, sizeof size_field, "%llu", member_size);
    put_field(header + 48, size_field, 10);
    memcpy(header + 58, "`\n", 2);

    if (fwrite(header, 1, 60, out) != 60 || fwrite(name, 1, name_len, out) != name_len ||
        (size > 0 && fwrite(data, 1, (size_t)size, out) != (size_t)size)) {
        free(data);
        fprintf(stderr, "ftlc-ar: write failed for '%s'\n", path);
        return 0;
    }
    free(data);
    if (member_size & 1) {
        if (fputc('\n', out) == EOF) {
            fprintf(stderr, "ftlc-ar: write failed for '%s'\n", path);
            return 0;
        }
    }
    return 1;
}

static int is_option_word(const char *arg) {
    if (!arg || !arg[0])
        return 0;
    for (const char *p = arg; *p; ++p) {
        if (!strchr("qrcstxdmovD", *p))
            return 0;
    }
    return 1;
}

int main(int argc, char **argv) {
    if (argc >= 2 && strcmp(argv[1], "ranlib") == 0)
        return 0;

    int first = 1;
    /* ar accepts the operation letters with or without a leading '-'. */
    if (first < argc && (argv[first][0] == '-' || is_option_word(argv[first])) &&
        argc > first + 1) {
        ++first;
    }
    const char *archive = NULL;
    int first_object = argc;
    for (int i = first; i < argc; ++i) {
        if (argv[i][0] == '-' && argv[i][1] != '\0')
            continue;
        if (!archive) {
            archive = argv[i];
            first_object = i + 1;
        }
        break;
    }
    if (!archive) {
        fprintf(stderr, "ftlc-ar: missing archive operand\n");
        return 1;
    }
    /* CMAKE_RANLIB may run the archive tool with only the archive path. */
    if (first_object == argc) {
        FILE *existing = fopen(archive, "rb");
        if (existing) {
            fclose(existing);
            return 0;
        }
    }

    FILE *out = fopen(archive, "wb");
    if (!out) {
        fprintf(stderr, "ftlc-ar: cannot create '%s'\n", archive);
        return 1;
    }
    if (fwrite("!<arch>\n", 1, 8, out) != 8) {
        fclose(out);
        fprintf(stderr, "ftlc-ar: write failed for '%s'\n", archive);
        return 1;
    }
    for (int i = first_object; i < argc; ++i) {
        if (argv[i][0] == '-' && argv[i][1] != '\0')
            continue;
        if (!write_member(out, argv[i])) {
            fclose(out);
            return 1;
        }
    }
    if (fclose(out) != 0) {
        fprintf(stderr, "ftlc-ar: write failed for '%s'\n", archive);
        return 1;
    }
    return 0;
}
