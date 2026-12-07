#include <stddef.h>

#include <sane/sane.h>

static const SANE_Device latin1 = {
  "latin1", "Caf\xe9", "Mod\xe8le", "num\xe9riseur"
};
static const SANE_Device utf8 = {
  "utf8", "Caf\xc3\xa9", "Mod\xc3\xa8le", "num\xc3\xa9riseur"
};
static const SANE_Device *devices[] = {&latin1, &utf8, NULL};

SANE_Status
sane_encodingtest_init(SANE_Int *version, SANE_Auth_Callback authorize)
{
  (void) authorize;
  if(version)
    *version = SANE_VERSION_CODE(SANE_CURRENT_MAJOR, SANE_CURRENT_MINOR, 0);
  return SANE_STATUS_GOOD;
}

void
sane_encodingtest_exit(void)
{
}

SANE_Status
sane_encodingtest_get_devices(const SANE_Device ***list, SANE_Bool local_only)
{
  (void) local_only;
  *list = devices;
  return SANE_STATUS_GOOD;
}
