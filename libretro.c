#include "libretro.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>

#include "MSX.h"
#include "EMULib.h"
#include "Sound.h"

static uint16_t* image_buffer;
static unsigned image_buffer_width;
static unsigned image_buffer_height;

static uint16_t XPal[80];
static uint16_t BPal[256];
static uint16_t XPal0;


#define SND_RATE 48000

#define WIDTH  272
#define HEIGHT 228
#ifdef PSP
#define PIXEL(R,G,B)    (pixel)(((31*(B)/255)<<11)|((63*(G)/255)<<5)|(31*(R)/255))
#else
#define PIXEL(R,G,B)    (pixel)(((31*(R)/255)<<11)|((63*(G)/255)<<5)|(31*(B)/255))
#endif

#define XBuf image_buffer
#define WBuf image_buffer
#include "CommonMux.h"

#define IS_JS_EVENT   0x10000
#define MASK_JS_EVENT 0x0FFFF

#define MSX_GAMEPAD_MAP_SIZE 16
static unsigned msx_gamepad_map[MSX_GAMEPAD_MAP_SIZE*2];
static char *msx_gamepad_map_names[] = {
    "up", "down", "left", "right",
    "start", "select",
    "a", "b", "x", "y",
    "l", "r", "l2", "r2", "l3", "r3"
};

static const unsigned msx_gamepad_map_inputs[] = {
    RETRO_DEVICE_ID_JOYPAD_UP,
    RETRO_DEVICE_ID_JOYPAD_DOWN,
    RETRO_DEVICE_ID_JOYPAD_LEFT,
    RETRO_DEVICE_ID_JOYPAD_RIGHT,
    RETRO_DEVICE_ID_JOYPAD_START,
    RETRO_DEVICE_ID_JOYPAD_SELECT,
    RETRO_DEVICE_ID_JOYPAD_B,
    RETRO_DEVICE_ID_JOYPAD_A,
    RETRO_DEVICE_ID_JOYPAD_Y,
    RETRO_DEVICE_ID_JOYPAD_X,
    RETRO_DEVICE_ID_JOYPAD_L,
    RETRO_DEVICE_ID_JOYPAD_R,
    RETRO_DEVICE_ID_JOYPAD_L2,
    RETRO_DEVICE_ID_JOYPAD_R2,
    RETRO_DEVICE_ID_JOYPAD_L3,
    RETRO_DEVICE_ID_JOYPAD_R3,
};

static int msx_translate_button(int controller, const char *name);

static const char *map_options = "Map %d_%s; js_left|js_right|js_up|js_down|js_btn1|js_btn2|"
    "0|1|2|3|4|5|6|7|8|9|a|b|c|d|e|f|g|h|i|j|k|l|m|n|o|p|q|r|s|t|u|v|w|x|y|z|"
    "kbd_up|kbd_down|kbd_left|kbd_right|kbd_f1|kbd_f2|kbd_f3|kbd_f4|kbd_f5|"
    "kbd_escape|kbd_back|kbd_tab|kbd_return|kbd_ctrl|kbd_shift|"
    "kbd_caps|kbd_space|kbd_graph|kbd_code|"
    "kbd_select|kbd_home|kbd_insert|kbd_delete";

static const char *msx_key_names[] = {
    "kbd_up", "kbd_down", "kbd_left", "kbd_right", "kbd_f1", "kbd_f2", "kbd_f3", "kbd_f4", "kbd_f5",
    "kbd_escape", "kbd_back", "kbd_tab", "kbd_return", "kbd_ctrl", "kbd_shift",
    "kbd_caps", "kbd_space", "kbd_graph", "kbd_code",
    "kbd_select", "kbd_home", "kbd_insert", "kbd_delete",
    NULL
};

static const int msx_key_values[] = {
    KBD_UP, KBD_DOWN, KBD_LEFT, KBD_RIGHT, KBD_F1, KBD_F2, KBD_F3, KBD_F4, KBD_F5,
    KBD_ESCAPE, KBD_BS, KBD_TAB, KBD_ENTER, KBD_CONTROL, KBD_SHIFT,
    KBD_CAPSLOCK, KBD_SPACE, KBD_GRAPH, KBD_COUNTRY,
    KBD_SELECT, KBD_HOME, KBD_INSERT, KBD_DELETE,
    0
};

static const char *msx_js_names[] = {
    "js_up", "js_down", "js_left", "js_right", "js_btn1", "js_btn2"
};

uint16_t joy_state = 0;

uint8_t XKeyState[20];
#define XKBD_SET(K) XKeyState[Keys[K][0]]&=~Keys[K][1]
#define XKBD_RES(K) XKeyState[Keys[K][0]]|=Keys[K][1]

retro_log_printf_t log_cb = NULL;
static retro_video_refresh_t video_cb = NULL;
static retro_input_poll_t input_poll_cb = NULL;
static retro_input_state_t input_state_cb = NULL;
static retro_environment_t environ_cb = NULL;
static retro_audio_sample_batch_t audio_batch_cb = NULL;
static struct retro_perf_callback perf_cb = {};

static retro_perf_tick_t max_frame_ticks = 0;

#define MAX_DISKS 10
#define MAX_DISK_FILENAME 512

static bool multiDisk = false;
static int disks = 0;
static int diskInserted = 0;
static char diskNames[MAX_DISKS][MAX_DISK_FILENAME];
static bool diskEjected = false;

/* Disk images come from an .m3u playlist, a single .dsk, or the legacy
 * "dir|disk1|disk2" path (fmsx_multidisk). They are swapped through the
 * libretro disk control interface or, legacy, retro_load_game_special. */

static bool disk_set_eject_state(bool ejected)
{
   if (ejected == diskEjected)
      return true;

   if (ejected)
      ChangeDisk(0, NULL);
   else if (diskInserted < disks && !ChangeDisk(0, diskNames[diskInserted]))
   {
      log_cb(RETRO_LOG_ERROR, "Failed to insert disk %s\n", diskNames[diskInserted]);
      return false;
   }

   diskEjected = ejected;
   return true;
}

static bool disk_get_eject_state(void)
{
   return diskEjected;
}

static unsigned disk_get_image_index(void)
{
   return diskInserted;
}

static bool disk_set_image_index(unsigned index)
{
   /* index == disks means "no disk" */
   if (!diskEjected || index > (unsigned)disks)
      return false;

   diskInserted = index;
   return true;
}

static unsigned disk_get_num_images(void)
{
   return disks;
}

static bool disk_replace_image_index(unsigned index, const struct retro_game_info *info)
{
   return false;
}

static bool disk_add_image_index(void)
{
   return false;
}

static struct retro_disk_control_callback disk_control = {
   disk_set_eject_state,
   disk_get_eject_state,
   disk_get_image_index,
   disk_set_image_index,
   disk_get_num_images,
   disk_replace_image_index,
   disk_add_image_index,
};

static bool add_disk(const char *dir, const char *name)
{
   if (disks >= MAX_DISKS)
   {
      log_cb(RETRO_LOG_ERROR, "Too many disks, %s ignored\n", name);
      return false;
   }

   char *diskName = diskNames[disks];
   if (dir && name[0] != '/')
      snprintf(diskName, MAX_DISK_FILENAME, "%s/%s", dir, name);
   else
      snprintf(diskName, MAX_DISK_FILENAME, "%s", name);

   disks++;
   log_cb(RETRO_LOG_INFO, "Disk[%d]=%s\n", disks - 1, diskName);
   return true;
}

static bool has_extension(const char *path, const char *ext)
{
   const char *dot = strrchr(path, '.');
   return dot && !strcasecmp(dot + 1, ext);
}

/* One image per line; relative paths are relative to the playlist */
static void load_m3u(const char *path)
{
   char dir[MAX_DISK_FILENAME];
   char line[MAX_DISK_FILENAME];

   snprintf(dir, sizeof(dir), "%s", path);
   char *slash = strrchr(dir, '/');
   if (slash)
      *slash = '\0';
   else
      strcpy(dir, ".");

   FILE *f = fopen(path, "r");
   if (!f)
   {
      log_cb(RETRO_LOG_ERROR, "Cannot open playlist %s\n", path);
      return;
   }

   while (fgets(line, sizeof(line), f))
   {
      char *start = line;
      while (*start == ' ' || *start == '\t')
         start++;

      char *end = start + strlen(start);
      while (end > start && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' ' || end[-1] == '\t'))
         *--end = '\0';

      if (*start && *start != '#')
         add_disk(dir, start);
   }
   fclose(f);
}

/* Legacy RetroX contract: "dir|disk1|disk2..." */
static void load_multidisk_path(const char *path)
{
   char buffer[MAX_DISK_FILENAME];
   snprintf(buffer, sizeof(buffer), "%s", path);

   char *dir = strtok(buffer, "|");
   char *name;
   while (dir && (name = strtok(NULL, "|")))
      add_disk(dir, name);
}

static int volume_master;
static int volume_psg;
static int volume_other;

typedef struct
{
   int retro;
   int fmsx;
}keymap_t;
keymap_t keymap[] =
{
{ RETROK_LEFT,      KBD_LEFT     },
{ RETROK_UP,        KBD_UP       },
{ RETROK_RIGHT,     KBD_RIGHT    },
{ RETROK_DOWN,      KBD_DOWN     },
{ RETROK_LSHIFT,    KBD_SHIFT    },
{ RETROK_RSHIFT,    KBD_SHIFT    },
{ RETROK_LCTRL,     KBD_CONTROL  },
{ RETROK_RCTRL,     KBD_CONTROL  },
{ RETROK_LALT,      KBD_GRAPH    },
{ RETROK_BACKSPACE, KBD_BS       },
{ RETROK_TAB,       KBD_TAB      },
{ RETROK_CAPSLOCK,  KBD_CAPSLOCK },
{ RETROK_END,       KBD_SELECT   },
{ RETROK_HOME,      KBD_HOME     },
{ RETROK_RETURN,    KBD_ENTER    },
{ RETROK_DELETE,    KBD_DELETE   },
{ RETROK_INSERT,    KBD_INSERT   },
{ RETROK_PAGEUP,    KBD_COUNTRY  },
{ RETROK_PAUSE,     KBD_STOP     },
{ RETROK_F1,        KBD_F1       },
{ RETROK_F2,        KBD_F2       },
{ RETROK_F3,        KBD_F3       },
{ RETROK_F4,        KBD_F4       },
{ RETROK_F5,        KBD_F5       },
{ RETROK_KP0,       KBD_NUMPAD0  },
{ RETROK_KP1,       KBD_NUMPAD1  },
{ RETROK_KP2,       KBD_NUMPAD2  },
{ RETROK_KP3,       KBD_NUMPAD3  },
{ RETROK_ESCAPE,    KBD_ESCAPE   },
{ RETROK_KP4,       KBD_NUMPAD4  },
{ RETROK_KP5,       KBD_NUMPAD5  },
{ RETROK_KP6,       KBD_NUMPAD6  },
{ RETROK_KP7,       KBD_NUMPAD7  },
{ RETROK_SPACE,     KBD_SPACE    },
{ RETROK_KP8,       KBD_NUMPAD8  },
{ RETROK_KP9,       KBD_NUMPAD9  },
/* Typing keys, by position on the international MSX keyboard: fMSX's Keys[]
 * table is indexed by the key's unshifted character, and SHIFT is passed
 * as its own key, so shifted symbols are the MSX's (SHIFT+2 is @). */
{ RETROK_0,         '0'          },
{ RETROK_1,         '1'          },
{ RETROK_2,         '2'          },
{ RETROK_3,         '3'          },
{ RETROK_4,         '4'          },
{ RETROK_5,         '5'          },
{ RETROK_6,         '6'          },
{ RETROK_7,         '7'          },
{ RETROK_8,         '8'          },
{ RETROK_9,         '9'          },
{ RETROK_a,         'a'          },
{ RETROK_b,         'b'          },
{ RETROK_c,         'c'          },
{ RETROK_d,         'd'          },
{ RETROK_e,         'e'          },
{ RETROK_f,         'f'          },
{ RETROK_g,         'g'          },
{ RETROK_h,         'h'          },
{ RETROK_i,         'i'          },
{ RETROK_j,         'j'          },
{ RETROK_k,         'k'          },
{ RETROK_l,         'l'          },
{ RETROK_m,         'm'          },
{ RETROK_n,         'n'          },
{ RETROK_o,         'o'          },
{ RETROK_p,         'p'          },
{ RETROK_q,         'q'          },
{ RETROK_r,         'r'          },
{ RETROK_s,         's'          },
{ RETROK_t,         't'          },
{ RETROK_u,         'u'          },
{ RETROK_v,         'v'          },
{ RETROK_w,         'w'          },
{ RETROK_x,         'x'          },
{ RETROK_y,         'y'          },
{ RETROK_z,         'z'          },
{ RETROK_MINUS,     '-'          },
{ RETROK_EQUALS,    '='          },
{ RETROK_BACKSLASH, '\\'         },
{ RETROK_LEFTBRACKET,  '['  },
{ RETROK_RIGHTBRACKET, ']'  },
{ RETROK_SEMICOLON, ';'          },
{ RETROK_QUOTE,     '\''         },
{ RETROK_BACKQUOTE, '`'          },
{ RETROK_COMMA,     ','          },
{ RETROK_PERIOD,    '.'          },
{ RETROK_SLASH,     '/'          }
};



void retro_get_system_info(struct retro_system_info *info)
{
   info->library_name = "fMSX";
   info->library_version = "3.9";
   info->need_fullpath = true;
   info->block_extract = false;
   info->valid_extensions = "rom|mx1|mx2|dsk|m3u";
}

void retro_get_system_av_info(struct retro_system_av_info *info)
{
   info->geometry.base_width = image_buffer_width ;
   info->geometry.base_height = image_buffer_height ;
   info->geometry.max_width = 640 ;
   info->geometry.max_height = 480 ;
   info->geometry.aspect_ratio = 0;
   info->timing.fps = 60.0;
   info->timing.sample_rate = SND_RATE;
}

void retro_init(void)
{
   int i;
   struct retro_log_callback log;


   if (environ_cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log))
      log_cb = log.log;
   else
      log_cb = NULL;

   image_buffer = malloc(640*480*sizeof(uint16_t));
   image_buffer_width =  272;
   image_buffer_height =  228;

   environ_cb(RETRO_ENVIRONMENT_GET_PERF_INTERFACE, &perf_cb);

}

void retro_deinit(void)
{
   if (image_buffer)
      free(image_buffer);

   image_buffer = NULL;
   image_buffer_width = 0;
   image_buffer_height = 0;

   perf_cb.perf_log();

   log_cb(RETRO_LOG_INFO, "maximum frame ticks : %llu\n", max_frame_ticks);
}

void retro_set_environment(retro_environment_t cb)
{
   environ_cb = cb;
   static const struct retro_controller_description port[] = {
//      { "RetroKeyboard", RETRO_DEVICE_KEYBOARD },
      { "RetroPad", RETRO_DEVICE_JOYPAD }
   };

   static const struct retro_controller_info ports[] = {
      { port, 1 },
//      { port, 1 },
      { 0 },
   };
   static const struct retro_variable vars[] = {
      { "fmsx_mode", "MSX Mode; MSX1|MSX2|MSX2+" },
      { "fmsx_video_mode", "MSX Video Mode; NTSC|PAL" },
      { "fmsx_fmpac", "FM-PAC available; false|true" },
      { "fmsx_volume_master", "Master Volume; 60|20|40|60|70|80|90|100" },
      { "fmsx_volume_psg",    "PSG Volume; 80|20|40|50|60|70|90|100" },
      { "fmsx_volume_other",  "SCC/FMPAC Volume; 50|20|40|50|60|70|80|90|100" },
      { "fmsx_allsprites", "Show all sprites; No|Yes" },
      { "fmsx_mapper_type_mode", "MSX Mapper Type Mode; MapperTypeA|MapperTypeB" },
      { "fmsx_multidisk", "MultiDisk support; true|false" },
      { NULL, NULL },
   };

    // dynamically add vars for button mappings

#define ORIGINAL_VARS_SIZE 9
#define EXTENDED_VARS_SIZE (ORIGINAL_VARS_SIZE + MSX_GAMEPAD_MAP_SIZE*2 + 1)

   static struct retro_variable vars_extended[EXTENDED_VARS_SIZE];
   for(int i=0; i<ORIGINAL_VARS_SIZE; i++) {
        vars_extended[i] = vars[i];
   }

   char var_name_buffer[256];
   for(int controller = 1; controller <=2; controller++) {
        for(int button = 0; button < MSX_GAMEPAD_MAP_SIZE; button++) {
            sprintf(var_name_buffer, "msx_gamepad_%d_%s", controller, msx_gamepad_map_names[button]);
            int var_index = (controller-1) * MSX_GAMEPAD_MAP_SIZE + button + ORIGINAL_VARS_SIZE;
            vars_extended[var_index].key = strdup(var_name_buffer);
            vars_extended[var_index].value = map_options;
        }
   }
   vars_extended[EXTENDED_VARS_SIZE - 1].key   = NULL;
   vars_extended[EXTENDED_VARS_SIZE - 1].value = NULL;

   cb(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO, (void*)ports);
   cb(RETRO_ENVIRONMENT_SET_VARIABLES, (void*)vars_extended);
   cb(RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE, &disk_control);
}

void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
void retro_set_audio_sample(retro_audio_sample_t unused) { }
void retro_set_input_poll(retro_input_poll_t cb) { input_poll_cb = cb; }
void retro_set_input_state(retro_input_state_t cb) { input_state_cb = cb; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }

void retro_set_controller_port_device(unsigned port, unsigned device)
{
}

void retro_reset(void)
{
   ResetMSX(Mode,RAMPages,VRAMPages);
}

size_t retro_serialize_size(void)
{
   return MAX_STASIZE;
}

bool retro_serialize(void *data, size_t size)
{
   if (!SaveState(data, size))
	   return false;

   return true;
}

bool retro_unserialize(const void *data, size_t size)
{
   if (LoadState((unsigned char*)data, size) == 0)
      return false;

   return true;
}

void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned a, bool b, const char * c) {}

void PutImage(void)
{
   ExitNow = 1;

}

static void check_variables(void)
{
   bool reset_sfx = false;
   struct retro_variable var;
   var.key = "fmsx_mode";
   var.value = NULL;

   Mode = 0;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "MSX1") == 0)
         Mode |= MSX_MSX1;
      else if (strcmp(var.value, "MSX2") == 0)
         Mode |= MSX_MSX2;
      else if (strcmp(var.value, "MSX2+") == 0)
         Mode |= MSX_MSX2P;
   }
   else
   {
      Mode |= MSX_MSX1;
   }

   var.key = "fmsx_video_mode";
   var.value = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "NTSC") == 0)
         Mode |= MSX_NTSC;
      else if (strcmp(var.value, "PAL") == 0)
         Mode |= MSX_PAL;
   }
   else
   {
      Mode |= MSX_NTSC;
   }

   var.key = "fmsx_mapper_type_mode";
   var.value = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "MapperTypeA") == 0)
         Mode |= MSX_GUESSA;
      else if (strcmp(var.value, "MapperTypeB") == 0)
         Mode |= MSX_GUESSB;
   }
   else
   {
      Mode |= MSX_GUESSA;
   }
   
   var.key = "fmsx_multidisk";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
	   multiDisk = strcmp(var.value, "true") == 0;
   }

   FMPACOn = 0;
   var.key = "fmsx_fmpac";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
	   FMPACOn = strcmp(var.value, "true") == 0;
   }

   volume_master = 60;
   var.key = "fmsx_volume_master";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
       volume_master = atoi(var.value);
   }

   volume_psg = 80;
   var.key = "fmsx_volume_psg";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
       volume_psg = atoi(var.value);
   }

   volume_other = 50;
   var.key = "fmsx_volume_other";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
       volume_other = atoi(var.value);
   }

   var.key = "fmsx_allsprites";
   var.value = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value && strcmp(var.value, "Yes") == 0)
       Mode |= MSX_ALLSPRITE;

   char buffer[256];
   for(int controller = 1; controller <= 2; controller++) {
       for(int button = 0; button < MSX_GAMEPAD_MAP_SIZE; button++) {
            sprintf(buffer, "msx_gamepad_%d_%s", controller, msx_gamepad_map_names[button]);
            var.key = buffer;
            var.value = NULL;
            if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
                int button_index = (controller - 1) * MSX_GAMEPAD_MAP_SIZE + button;
                int button_value = msx_translate_button(controller, var.value);
                msx_gamepad_map[button_index] = button_value;
                log_cb(RETRO_LOG_INFO, "%s mapped to code %d (%s)", var.key, button_value, var.value);
            }
       }
   }

   // enable joystick on port 1 & 2
   Mode |= MSX_JOY1;
   Mode |= MSX_JOY2;
}

static int msx_translate_ev_joystick(int controller, const char *name) {
    int mask = 0;
    for(int i=0; i<6; i++) {
        if (!strcmp(name, msx_js_names[i])) {
            mask = 1 << i;
            break;
        }
    }
    if (!mask) {
        log_cb(RETRO_LOG_WARN, "MSX event %s not found", name);
        return 0;
    }
    return IS_JS_EVENT | (mask << ((controller-1)*8));
}

static int msx_translate_ev_keyboard(const char *name) {
    int index = 0;
    do {
        const char *key_name = msx_key_names[index];
        if (!key_name) break;

        if (!strcmp(name, key_name)) return msx_key_values[index];
    } while (index++ < 100);

    log_cb(RETRO_LOG_WARN, "MSX event %s not found", name);
    return 0;
}

static bool starts_with(const char *s, const char *prefix) {
    if (strlen(s) < strlen(prefix)) return false;
    return !strncmp(s, prefix, strlen(prefix));
}

static int msx_translate_button(int controller, const char *name) {
    if (starts_with(name, "js_")) return msx_translate_ev_joystick(controller, name);
    if (starts_with(name, "kbd_")) return msx_translate_ev_keyboard(name);
    return name[0];
}

bool retro_load_game(const struct retro_game_info *info)
{
   int i;
   static char ROMName_buffer[MAXCARTS][1024];
   enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_RGB565;

   if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt))
   {
      if (log_cb)
         log_cb(RETRO_LOG_INFO, "RGB565 is not supported.\n");
      return false;
   }

   environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &ProgDir);

   check_variables();

   Verbose=1;

   UPeriod=100;


   disks = 0;
   diskInserted = 0;
   diskEjected = false;

   if (has_extension(info->path, "m3u"))
      load_m3u(info->path);
   else if (multiDisk && strchr(info->path, '|'))
      load_multidisk_path(info->path);
   else if (has_extension(info->path, "dsk"))
      add_disk(NULL, info->path);
   else
   {
      snprintf(ROMName_buffer[0], sizeof(ROMName_buffer[0]), "%s", info->path);
      ROMName[0] = ROMName_buffer[0];
      log_cb(RETRO_LOG_INFO, "Using rom %s\n", ROMName[0]);
   }

   if (disks > 0)
   {
      DSKName[0] = diskNames[0];
      log_cb(RETRO_LOG_INFO, "Using disk %s, total disks %d\n", DSKName[0], disks);
   }
   else if (has_extension(info->path, "m3u") || (multiDisk && strchr(info->path, '|')))
   {
      log_cb(RETRO_LOG_ERROR, "No disks in %s\n", info->path);
      return false;
   }

//   SETJOYTYPE(0,1);
//   ProgDir=".";

   static Image fMSX_image;
   fMSX_image.Cropped = 0;
   fMSX_image.D = 16;
   fMSX_image.Data = image_buffer;
   fMSX_image.W = image_buffer_width;
   fMSX_image.H = image_buffer_height;
   fMSX_image.L = image_buffer_width;

   GenericSetVideo(&fMSX_image,0,0,image_buffer_width,image_buffer_height);

   for(i = 0; i < 80; i++)
      SetColor(i, 0, 0, 0);

   for(i = 0; i < 256; i++)
     BPal[i]=PIXEL(((i>>2)&0x07)*255/7,((i>>5)&0x07)*255/7,(i&0x03)*255/3);

   memset((void *)XKeyState,0xFF,sizeof(XKeyState));

   InitSound(SND_RATE, 0);

   int maxChannels = AY8910_CHANNELS + YM2413_CHANNELS;
   SetChannels(volume_master * 255 / 100, (1<<maxChannels)-1);

   // Use same fmpac volume as scc for now, until I get some game for testing
   SetChannelsVolume(volume_psg / 100.0f, volume_other / 100.0f, 0, AY8910_CHANNELS);

   ExitNow = 1;
   StartMSX(Mode,RAMPages,VRAMPages);
   printf ("Mode %i, RAMPages %i, VRAMPages %i", Mode, RAMPages, VRAMPages);
   return true;
}

void SetColor(byte N,byte R,byte G,byte B)
{
  if(N)
     XPal[N]=PIXEL(R,G,B);
  else
     XPal0=PIXEL(R,G,B);
}


unsigned int InitAudio(unsigned int Rate,unsigned int Latency)
{
   return Rate;
}

void TrashAudio(void)
{
}

int PauseAudio(int Switch)
{
   return 1;
}

unsigned int GetFreeAudio(void)
{
  return 1024;
}

unsigned int WriteAudio(sample *Data,unsigned int Length)
{
   static uint16_t audio_buf[1024 * 2];
   int i;
   if (Length > 1024)
      Length = 1024;
   for (i=0; i < Length; i++)
   {
      audio_buf[i << 1]=Data[i];
      audio_buf[(i << 1) + 1]=Data[i];
   }


   return audio_batch_cb(audio_buf, Length);
}

unsigned int Joystick(void)
{
   return joy_state;
}

void Keyboard(void)
{

}

unsigned int Mouse(byte N)
{

}

unsigned int GetJoystick(void)
{
   return 1;
}
/* Legacy RetroX disk swap: insert the next disk */
bool retro_load_game_special(unsigned a, const struct retro_game_info *b, size_t c)
{
   if (disks == 0)
      return false;

   if (!disk_set_eject_state(true))
      return false;
   disk_set_image_index((diskInserted + 1) % disks);
   return disk_set_eject_state(false);
}

void retro_unload_game(void)
{
}

unsigned retro_get_region(void)
{
   return RETRO_REGION_NTSC;
}

void *retro_get_memory_data(unsigned id)
{
   return NULL;
}

size_t retro_get_memory_size(unsigned id)
{
   return 0;
}

#define RETRO_PERFORMANCE_INIT(name) \
   retro_perf_tick_t current_ticks;\
   static struct retro_perf_counter name = {#name};\
   if (!name.registered) perf_cb.perf_register(&(name));\
   current_ticks = name.total

#define RETRO_PERFORMANCE_START(name) perf_cb.perf_start(&(name))
#define RETRO_PERFORMANCE_STOP(name) \
   perf_cb.perf_stop(&(name));\
   current_ticks = name.total - current_ticks;\
   if (max_frame_ticks < current_ticks) max_frame_ticks = current_ticks


void read_input_state() {

   int i;
   
   for (i=0; i < 130; i++)
      KBD_RES(i);

   for (i=0; i < sizeof(keymap)/sizeof(keymap_t); i++)
      if (input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, keymap[i].retro))
         KBD_SET(keymap[i].fmsx);

   joy_state = 0;
   for(int port = 0; port<2; port++) {
      for(int id = 0; id < MSX_GAMEPAD_MAP_SIZE; id++) {
          if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, msx_gamepad_map_inputs[id])) {
              int mapped_event = msx_gamepad_map[port * MSX_GAMEPAD_MAP_SIZE + id];
              if (!mapped_event) continue;

              if (mapped_event & IS_JS_EVENT) {
                  joy_state |= mapped_event & MASK_JS_EVENT;
              } else {
                  KBD_SET(mapped_event);
              }
          }
      }
   }
}

#ifdef PSP
#include <pspgu.h>
#endif
void retro_run(void)
{
   int i;
   bool updated = false;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated)
      check_variables();

   input_poll_cb();

   read_input_state();

   RETRO_PERFORMANCE_INIT(core_retro_run);
   RETRO_PERFORMANCE_START(core_retro_run);

   RunZ80(&CPU);
   RenderAndPlayAudio(SND_RATE / 60);

   RETRO_PERFORMANCE_STOP(core_retro_run);

   fflush(stdout);

#ifdef PSP
   static unsigned int __attribute__((aligned(16))) d_list[32];
   void* const texture_vram_p = (void*) (0x44200000 - (640 * 480)); // max VRAM address - frame size

   sceKernelDcacheWritebackRange(XBuf, 256*240 );
   sceGuStart(GU_DIRECT, d_list);
   sceGuCopyImage(GU_PSM_5650, 0, 0, image_buffer_width, image_buffer_height, image_buffer_width, image_buffer, 0, 0, image_buffer_width, texture_vram_p);

   sceGuTexSync();
   sceGuTexImage(0, 512, 256, image_buffer_width, texture_vram_p);
   sceGuTexMode(GU_PSM_5650, 0, 0, GU_FALSE);
   sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
   sceGuDisable(GU_BLEND);
   sceGuFinish();

   video_cb(texture_vram_p, image_buffer_width, image_buffer_height, image_buffer_width * sizeof(uint16_t));
#else
   video_cb(image_buffer, image_buffer_width, image_buffer_height, image_buffer_width * sizeof(uint16_t));
#endif



}

unsigned retro_api_version(void) { return RETRO_API_VERSION; }
