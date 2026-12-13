/*
 * Mock libsane backend for the SaneDev_snap params-cache regression test and
 * the option-array tests.
 *
 * Emulates the epsonscan2 backend behavior (see epsonscan2_bug.md):
 * - sane_get_parameters() returns SANE_STATUS_INVAL on a second call after
 *   sane_start (finding 18: the wrapper's get_parameters succeeds, but
 *   snap()'s redundant call fails without the params-cache fix).
 * - sane_read() accepts any request size and serves a deterministic byte
 *   stream (finding 13: the real backend accepts per-scanline reads).
 *
 * It also exposes scalar and vector options for the array-option tests. The
 * vector storage starts at a distinctive sentinel so a partial write is
 * visible when the value is read back.
 *
 * Loaded via LD_PRELOAD in a dedicated subprocess (see
 * tests/test_snap_chunked_read.py and tests/mock/run_options_mock.py) so it
 * only shadows libsane inside the test's controlled process.
 *
 * Scenario knobs (environment variables):
 *   SNAP_MOCK_DEPTH      1 or 8 (default 8)
 *   SNAP_MOCK_PARTIAL    1 = truncate the final scanline by 7 bytes
 */
#include <sane/sane.h>

#include <stdlib.h>
#include <string.h>

#define MOCK_DEVICE "mock:0"
#define MOCK_LINES   2280
#define MOCK_PPL_8   2280
#define MOCK_BPL_8   2280
#define MOCK_PPL_1   1700
#define MOCK_BPL_1   213

#define MOCK_OPTION_COUNT 11
#define MOCK_ARRAY_VALUES 6
#define MOCK_FIXED_VALUES 3
#define MOCK_STRING_SIZE  32

enum
{
  OPT_NUM_OPTIONS = 0,
  OPT_INT_SCALAR,
  OPT_FIXED_SCALAR,
  OPT_STRING_SCALAR,
  OPT_INT_ARRAY,
  OPT_FIXED_ARRAY,
  OPT_INT_ARRAY_RANGE,
  OPT_INT_ARRAY_WORD_LIST,
  OPT_INT_ARRAY_INACTIVE,
  OPT_INT_ARRAY_MALFORMED,
  OPT_BOOL_SCALAR
};

static SANE_Int g_depth = 8;
static SANE_Int g_partial = 0;
static long g_offset = 0;
static int g_started = 0;
static int g_get_params_count = 0;

static SANE_Int g_int_scalar;
static SANE_Fixed g_fixed_scalar;
static SANE_Bool g_bool_scalar;
static char g_string_scalar[MOCK_STRING_SIZE];
static SANE_Int g_int_array[MOCK_ARRAY_VALUES];
static SANE_Fixed g_fixed_array[MOCK_FIXED_VALUES];
static SANE_Int g_int_array_range[MOCK_ARRAY_VALUES];
static SANE_Int g_int_array_word_list[MOCK_ARRAY_VALUES];
static SANE_Int g_int_array_inactive[MOCK_ARRAY_VALUES];

static const SANE_Range g_int_range = { 0, 255, 1 };
static const SANE_Word g_int_word_list[] = { 3, 1, 2, 3 };

static const SANE_Option_Descriptor g_options[MOCK_OPTION_COUNT] = {
  { "", "Number of options",
    "Read-only option that specifies how many options a specific device supports.",
    SANE_TYPE_INT, SANE_UNIT_NONE, sizeof(SANE_Int), SANE_CAP_SOFT_DETECT,
    SANE_CONSTRAINT_NONE, { 0 } },
  { "int-scalar", "Integer scalar", "A single integer.",
    SANE_TYPE_INT, SANE_UNIT_NONE, sizeof(SANE_Int),
    SANE_CAP_SOFT_SELECT | SANE_CAP_SOFT_DETECT,
    SANE_CONSTRAINT_NONE, { 0 } },
  { "fixed-scalar", "Fixed scalar", "A single fixed-point value.",
    SANE_TYPE_FIXED, SANE_UNIT_NONE, sizeof(SANE_Fixed),
    SANE_CAP_SOFT_SELECT | SANE_CAP_SOFT_DETECT,
    SANE_CONSTRAINT_NONE, { 0 } },
  { "string-scalar", "String scalar", "A string longer than one SANE word.",
    SANE_TYPE_STRING, SANE_UNIT_NONE, MOCK_STRING_SIZE,
    SANE_CAP_SOFT_SELECT | SANE_CAP_SOFT_DETECT,
    SANE_CONSTRAINT_NONE, { 0 } },
  { "int-array", "Integer array", "Six integers.",
    SANE_TYPE_INT, SANE_UNIT_NONE,
    (SANE_Int)(MOCK_ARRAY_VALUES * sizeof(SANE_Int)),
    SANE_CAP_SOFT_SELECT | SANE_CAP_SOFT_DETECT,
    SANE_CONSTRAINT_NONE, { 0 } },
  { "fixed-array", "Fixed array", "Three fixed-point values.",
    SANE_TYPE_FIXED, SANE_UNIT_NONE,
    (SANE_Int)(MOCK_FIXED_VALUES * sizeof(SANE_Fixed)),
    SANE_CAP_SOFT_SELECT | SANE_CAP_SOFT_DETECT,
    SANE_CONSTRAINT_NONE, { 0 } },
  { "int-array-range", "Integer array range", "Six integers in 0..255.",
    SANE_TYPE_INT, SANE_UNIT_NONE,
    (SANE_Int)(MOCK_ARRAY_VALUES * sizeof(SANE_Int)),
    SANE_CAP_SOFT_SELECT | SANE_CAP_SOFT_DETECT,
    SANE_CONSTRAINT_RANGE, { .range = &g_int_range } },
  { "int-array-word-list", "Integer array word list",
    "Six integers from a word list.",
    SANE_TYPE_INT, SANE_UNIT_NONE,
    (SANE_Int)(MOCK_ARRAY_VALUES * sizeof(SANE_Int)),
    SANE_CAP_SOFT_SELECT | SANE_CAP_SOFT_DETECT,
    SANE_CONSTRAINT_WORD_LIST, { .word_list = g_int_word_list } },
  { "int-array-inactive", "Integer array inactive",
    "A vector that is currently inactive.",
    SANE_TYPE_INT, SANE_UNIT_NONE,
    (SANE_Int)(MOCK_ARRAY_VALUES * sizeof(SANE_Int)),
    SANE_CAP_SOFT_SELECT | SANE_CAP_SOFT_DETECT | SANE_CAP_INACTIVE,
    SANE_CONSTRAINT_NONE, { 0 } },
  { "int-array-malformed", "Integer array malformed",
    "A vector whose size is not a whole number of words.",
    SANE_TYPE_INT, SANE_UNIT_NONE, 6,
    SANE_CAP_SOFT_SELECT | SANE_CAP_SOFT_DETECT,
    SANE_CONSTRAINT_NONE, { 0 } },
  { "bool-scalar", "Boolean scalar", "A single boolean.",
    SANE_TYPE_BOOL, SANE_UNIT_NONE, sizeof(SANE_Bool),
    SANE_CAP_SOFT_SELECT | SANE_CAP_SOFT_DETECT,
    SANE_CONSTRAINT_NONE, { 0 } },
};

static void
mock_reset_options(void)
{
  static const SANE_Int int_defaults[MOCK_ARRAY_VALUES] =
    { 7, 8, 9, 10, 11, 12 };
  static const SANE_Int range_defaults[MOCK_ARRAY_VALUES] =
    { 4, 6, 8, 10, 12, 14 };
  static const SANE_Int word_list_defaults[MOCK_ARRAY_VALUES] =
    { 1, 2, 3, 1, 2, 3 };
  static const SANE_Int inactive_defaults[MOCK_ARRAY_VALUES] =
    { 21, 22, 23, 24, 25, 26 };

  g_int_scalar = 42;
  g_fixed_scalar = SANE_FIX(1.5);
  g_bool_scalar = SANE_TRUE;
  strcpy(g_string_scalar, "abc");
  memcpy(g_int_array, int_defaults, sizeof(g_int_array));
  g_fixed_array[0] = SANE_FIX(9.5);
  g_fixed_array[1] = SANE_FIX(8.5);
  g_fixed_array[2] = SANE_FIX(7.5);
  memcpy(g_int_array_range, range_defaults, sizeof(g_int_array_range));
  memcpy(g_int_array_word_list, word_list_defaults,
         sizeof(g_int_array_word_list));
  memcpy(g_int_array_inactive, inactive_defaults,
         sizeof(g_int_array_inactive));
}

static void
mock_configure(void)
{
  const char *v;
  if((v = getenv("SNAP_MOCK_DEPTH")))
    g_depth = atoi(v);
  if((v = getenv("SNAP_MOCK_PARTIAL")))
    g_partial = atoi(v);
}

/* Deterministic stream: byte k = (k*37 + 11) % 256 */
static SANE_Byte
mock_byte(long k)
{
  return (SANE_Byte)(((k * 37 + 11) % 256));
}

static long
mock_stream_len(void)
{
  long full = MOCK_LINES * (g_depth == 1 ? MOCK_BPL_1 : MOCK_BPL_8);
  if(g_partial)
    full -= 7;
  return full;
}

SANE_Status
sane_init(SANE_Int *version_code, SANE_Auth_Callback authorize)
{
  (void)authorize;
  mock_configure();
  mock_reset_options();
  g_offset = 0;
  g_started = 0;
  g_get_params_count = 0;
  if(version_code)
    *version_code = SANE_VERSION_CODE(SANE_CURRENT_MAJOR,
                                      SANE_CURRENT_MINOR, 0);
  return SANE_STATUS_GOOD;
}

void
sane_exit(void)
{
}

SANE_Status
sane_get_devices(const SANE_Device ***device_list, SANE_Bool local_only)
{
  (void)local_only;
  static const SANE_Device device = {
    MOCK_DEVICE, "Mock Vendor", "Mock Scanner", "virtual device"
  };
  static const SANE_Device *devices[] = { &device, NULL };
  *device_list = devices;
  return SANE_STATUS_GOOD;
}

SANE_Status
sane_open(SANE_String_Const devicename, SANE_Handle *handle)
{
  (void)devicename;
  *handle = (SANE_Handle)&g_started;
  mock_reset_options();
  g_started = 0;
  g_get_params_count = 0;
  g_offset = 0;
  return SANE_STATUS_GOOD;
}

void
sane_close(SANE_Handle handle)
{
  (void)handle;
}

void
sane_cancel(SANE_Handle handle)
{
  (void)handle;
}

const SANE_Option_Descriptor *
sane_get_option_descriptor(SANE_Handle handle, SANE_Int option)
{
  (void)handle;
  if(option < 0 || option >= MOCK_OPTION_COUNT)
    return NULL;
  return &g_options[option];
}

static SANE_Status
control_array(SANE_Action action, void *value, void *storage, size_t size)
{
  if(action == SANE_ACTION_GET_VALUE)
    {
      memcpy(value, storage, size);
      return SANE_STATUS_GOOD;
    }
  if(action == SANE_ACTION_SET_VALUE)
    {
      memcpy(storage, value, size);
      return SANE_STATUS_GOOD;
    }
  return SANE_STATUS_INVAL;
}

SANE_Status
sane_control_option(SANE_Handle handle, SANE_Int option, SANE_Action action,
                    void *value, SANE_Int *info)
{
  (void)handle;
  if(info)
    *info = 0;

  switch(option)
    {
      case OPT_NUM_OPTIONS:
        if(action == SANE_ACTION_GET_VALUE)
          {
            *(SANE_Int *)value = MOCK_OPTION_COUNT;
            return SANE_STATUS_GOOD;
          }
        return SANE_STATUS_INVAL;
      case OPT_INT_SCALAR:
        if(action == SANE_ACTION_GET_VALUE)
          {
            *(SANE_Int *)value = g_int_scalar;
            return SANE_STATUS_GOOD;
          }
        if(action == SANE_ACTION_SET_VALUE)
          {
            g_int_scalar = *(SANE_Int *)value;
            return SANE_STATUS_GOOD;
          }
        return SANE_STATUS_INVAL;
      case OPT_FIXED_SCALAR:
        if(action == SANE_ACTION_GET_VALUE)
          {
            *(SANE_Fixed *)value = g_fixed_scalar;
            return SANE_STATUS_GOOD;
          }
        if(action == SANE_ACTION_SET_VALUE)
          {
            g_fixed_scalar = *(SANE_Fixed *)value;
            return SANE_STATUS_GOOD;
          }
        return SANE_STATUS_INVAL;
      case OPT_STRING_SCALAR:
        if(action == SANE_ACTION_GET_VALUE)
          {
            memcpy(value, g_string_scalar, sizeof(g_string_scalar));
            return SANE_STATUS_GOOD;
          }
        if(action == SANE_ACTION_SET_VALUE)
          {
            memcpy(g_string_scalar, value, sizeof(g_string_scalar));
            g_string_scalar[sizeof(g_string_scalar) - 1] = '\0';
            return SANE_STATUS_GOOD;
          }
        return SANE_STATUS_INVAL;
      case OPT_INT_ARRAY:
        return control_array(action, value, g_int_array, sizeof(g_int_array));
      case OPT_FIXED_ARRAY:
        return control_array(action, value, g_fixed_array,
                             sizeof(g_fixed_array));
      case OPT_INT_ARRAY_RANGE:
        return control_array(action, value, g_int_array_range,
                             sizeof(g_int_array_range));
      case OPT_INT_ARRAY_WORD_LIST:
        return control_array(action, value, g_int_array_word_list,
                             sizeof(g_int_array_word_list));
      case OPT_INT_ARRAY_INACTIVE:
        return SANE_STATUS_INVAL;
      case OPT_INT_ARRAY_MALFORMED:
        return SANE_STATUS_INVAL;
      case OPT_BOOL_SCALAR:
        if(action == SANE_ACTION_GET_VALUE)
          {
            *(SANE_Bool *)value = g_bool_scalar;
            return SANE_STATUS_GOOD;
          }
        if(action == SANE_ACTION_SET_VALUE)
          {
            g_bool_scalar = *(SANE_Bool *)value;
            return SANE_STATUS_GOOD;
          }
        return SANE_STATUS_INVAL;
      default:
        return SANE_STATUS_INVAL;
    }
}

SANE_Status
sane_get_select_fd(SANE_Handle handle, SANE_Int *fd)
{
  (void)handle;
  (void)fd;
  return SANE_STATUS_INVAL;
}

SANE_Status
sane_start(SANE_Handle handle)
{
  (void)handle;
  g_started = 1;
  g_get_params_count = 0;
  return SANE_STATUS_GOOD;
}

SANE_Status
sane_get_parameters(SANE_Handle handle, SANE_Parameters *params)
{
  (void)handle;

  /* Replicate epsonscan2 behavior: the first sane_get_parameters call after
     sane_start succeeds; subsequent calls return INVAL. This is the bug that
     finding 18 identified - the python-sane wrapper's get_parameters() call
     succeeds, but snap()'s redundant second call fails. */
  if(g_started)
    {
      ++g_get_params_count;
      if(g_get_params_count > 1)
        return SANE_STATUS_INVAL;
    }

  memset(params, 0, sizeof(*params));
  params->format = SANE_FRAME_GRAY;
  params->last_frame = SANE_TRUE;
  if(g_depth == 1)
    {
      params->pixels_per_line = MOCK_PPL_1;
      params->lines = MOCK_LINES;
      params->depth = 1;
      params->bytes_per_line = MOCK_BPL_1;
    }
  else
    {
      params->pixels_per_line = MOCK_PPL_8;
      params->lines = MOCK_LINES;
      params->depth = 8;
      params->bytes_per_line = MOCK_BPL_8;
    }
  return SANE_STATUS_GOOD;
}

SANE_Status
sane_read(SANE_Handle handle, SANE_Byte *data, SANE_Int max_length,
          SANE_Int *length)
{
  (void)handle;
  *length = 0;

  if(!g_started)
    return SANE_STATUS_INVAL;

  long stream_len = mock_stream_len();
  if(g_offset >= stream_len)
    return SANE_STATUS_EOF;

  long avail = stream_len - g_offset;
  SANE_Int n = max_length < avail ? max_length : (SANE_Int)avail;
  long k = g_offset;
  SANE_Int i;
  for(i = 0; i < n; ++i, ++k)
    data[i] = mock_byte(k);
  g_offset += n;
  *length = n;
  return SANE_STATUS_GOOD;
}

SANE_String_Const
sane_strstatus(SANE_Status status)
{
  switch(status)
    {
      case SANE_STATUS_GOOD:           return "Success";
      case SANE_STATUS_UNSUPPORTED:    return "Operation is not supported";
      case SANE_STATUS_CANCELLED:      return "Operation was cancelled";
      case SANE_STATUS_DEVICE_BUSY:    return "Device busy";
      case SANE_STATUS_INVAL:          return "Invalid argument";
      case SANE_STATUS_EOF:            return "End of file reached";
      case SANE_STATUS_JAMMED:         return "Document feeder jammed";
      case SANE_STATUS_NO_DOCS:        return "Document feeder out of documents";
      case SANE_STATUS_COVER_OPEN:     return "Scanner cover is open";
      case SANE_STATUS_IO_ERROR:       return "I/O error";
      case SANE_STATUS_NO_MEM:         return "Out of memory";
      case SANE_STATUS_ACCESS_DENIED:  return "Access denied";
      default:                         return "Unknown status";
    }
}
