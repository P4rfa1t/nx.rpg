#ifndef RSL_MTP_CORE_H
#define RSL_MTP_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct MtpCore MtpCore;
typedef bool (*MtpRead)(void *, void *, size_t);
typedef bool (*MtpWrite)(void *, const void *, size_t);
typedef void (*MtpProgress)(void *context, const char *path,
                            uint64_t bytes, uint64_t total,
                            bool finished, bool ok, bool upload);

MtpCore *mtp_core_new(const char *root, MtpRead read, MtpWrite write,
                      MtpProgress progress, void *context);
/* Optional reader for the append-only launcher log. Returns 0 if inactive. */
typedef int (*MtpLogRead)(const char*, uint64_t, void*, size_t);
void mtp_core_set_log_reader(MtpCore *core, MtpLogRead reader);
/* Failure of the most recent step, valid until the next command. */
const char *mtp_core_error(const MtpCore *core);
bool mtp_core_step(MtpCore *core);
void mtp_core_free(MtpCore *core);

#endif
