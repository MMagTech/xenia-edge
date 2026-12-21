// pad-hold: while one program runs, every real game controller is held for
// that program alone, so that a front end, a desktop or a launcher behind its
// window doesn't react to the presses too.
//
// How: each real controller's input node is grabbed (EVIOCGRAB), which gives
// its events to this process only, and they are passed on to a made-up
// controller (uinput) that the program is told to use, through SDL's
// environment variables. When the program ends, for any reason, this process
// ends with it. When this process ends, for any reason (SIGKILL included),
// the kernel closes its files: the grab and the made-up controller go, and
// everybody else has the real one again. Nothing is left behind.
//
// The program behind sees the made-up controller too, unless it is told not
// to look: an SDL program ignores it with
//   SDL_GAMECONTROLLER_IGNORE_DEVICES=0x1209/0x0001
// in its environment. 1209:0001 is an id kept for private tests (pid.codes);
// --id takes another, should the program behind already ignore one.
//
// Needs to read /dev/input/event* and write /dev/uinput. Where only root may,
// a udev rule with TAG+="uaccess" gives them to the person at the desktop.
//
// build: cc -O2 -Wall -o pad-hold pad-hold.c
// usage: pad-hold [--id VVVV:PPPP] [--source /dev/input/eventN] -- PROGRAM ARGS...
//          runs PROGRAM with the controllers held. --source holds only that
//          one, whatever it is.
//        pad-hold [--id VVVV:PPPP] --test-source SECONDS
//          to try pad-hold itself: makes a made-up controller shaped like an
//          Xbox Wireless Controller over Bluetooth and presses what it reads
//          from standard input, one a line (A, B, X, Y, START, BACK, GUIDE,
//          LB, LT, RT, LX, RX, UP, or WAIT SECONDS). Hold it with --source.
// Log lines go to standard error, each starting "[pad-hold]".
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define VERSION 0x0001
#define MAX_PADS 4
#define BITS(n) (((n) + 8 * sizeof(unsigned long) - 1) / (8 * sizeof(unsigned long)))
#define TEST(bit, arr) (((arr)[(bit) / (8 * sizeof(unsigned long))] >> ((bit) % (8 * sizeof(unsigned long)))) & 1)

static unsigned gVendor = 0x1209, gProduct = 0x0001;

static void say(const char* fmt, ...) {
  struct timespec t;
  clock_gettime(CLOCK_REALTIME, &t);
  struct tm tm;
  localtime_r(&t.tv_sec, &tm);
  fprintf(stderr, "[pad-hold] %02d:%02d:%02d ", tm.tm_hour, tm.tm_min, tm.tm_sec);
  va_list a;
  va_start(a, fmt);
  vfprintf(stderr, fmt, a);
  va_end(a);
  fputc('\n', stderr);
}

// The made-up pad's layout is an Xbox 360 pad's as Linux's xpad driver gives
// it, which SDL numbers b0..b10 and a0..a5 in code order.
static const int kKeys[] = {BTN_A, BTN_B, BTN_X, BTN_Y, BTN_TL, BTN_TR,
                            BTN_SELECT, BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR};
#define STICK_MIN -32768
#define STICK_MAX 32767
#define TRIG_MAX 1023

static int emit(int fd, int type, int code, int value) {
  struct input_event e;
  memset(&e, 0, sizeof e);
  e.type = type;
  e.code = code;
  e.value = value;
  return write(fd, &e, sizeof e) == sizeof e ? 0 : -1;
}

static int abs_setup(int fd, int code, int min, int max) {
  struct uinput_abs_setup a;
  memset(&a, 0, sizeof a);
  a.code = code;
  a.absinfo.minimum = min;
  a.absinfo.maximum = max;
  return ioctl(fd, UI_ABS_SETUP, &a);
}

static int make_pad(const char* name, int bt_shape) {
  int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return -1;
  int ok = ioctl(fd, UI_SET_EVBIT, EV_KEY) == 0 && ioctl(fd, UI_SET_EVBIT, EV_ABS) == 0;
  for (size_t i = 0; i < sizeof kKeys / sizeof *kKeys; ++i)
    ok = ok && ioctl(fd, UI_SET_KEYBIT, kKeys[i]) == 0;
  int axes_xpad[] = {ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ};
  int axes_bt[] = {ABS_X, ABS_Y, ABS_Z, ABS_RZ, ABS_GAS, ABS_BRAKE};
  int* axes = bt_shape ? axes_bt : axes_xpad;
  for (int i = 0; i < 6; ++i) ok = ok && ioctl(fd, UI_SET_ABSBIT, axes[i]) == 0;
  ok = ok && ioctl(fd, UI_SET_ABSBIT, ABS_HAT0X) == 0 && ioctl(fd, UI_SET_ABSBIT, ABS_HAT0Y) == 0;
  struct uinput_setup s;
  memset(&s, 0, sizeof s);
  s.id.bustype = BUS_USB;
  s.id.vendor = gVendor;
  s.id.product = gProduct;
  s.id.version = VERSION;
  snprintf(s.name, sizeof s.name, "%s", name);
  ok = ok && ioctl(fd, UI_DEV_SETUP, &s) == 0;
  if (bt_shape) {
    // As the real one reports: sticks 0..65535, triggers 0..1023.
    for (int i = 0; i < 4; ++i) ok = ok && abs_setup(fd, axes[i], 0, 65535) == 0;
    ok = ok && abs_setup(fd, ABS_GAS, 0, 1023) == 0 && abs_setup(fd, ABS_BRAKE, 0, 1023) == 0;
  } else {
    ok = ok && abs_setup(fd, ABS_X, STICK_MIN, STICK_MAX) == 0 &&
         abs_setup(fd, ABS_Y, STICK_MIN, STICK_MAX) == 0 &&
         abs_setup(fd, ABS_RX, STICK_MIN, STICK_MAX) == 0 &&
         abs_setup(fd, ABS_RY, STICK_MIN, STICK_MAX) == 0 &&
         abs_setup(fd, ABS_Z, 0, TRIG_MAX) == 0 && abs_setup(fd, ABS_RZ, 0, TRIG_MAX) == 0;
  }
  ok = ok && abs_setup(fd, ABS_HAT0X, -1, 1) == 0 && abs_setup(fd, ABS_HAT0Y, -1, 1) == 0;
  ok = ok && ioctl(fd, UI_DEV_CREATE) == 0;
  if (!ok) {
    close(fd);
    return -1;
  }
  return fd;
}

// ---- holding ----------------------------------------------------------------

struct Real {
  int fd;  // -1: slot free
  char node[32];
  char name[128];
  int bt;  // right stick on Z/RZ, triggers on BRAKE/GAS
  struct input_absinfo abs[ABS_CNT];
};
static struct Real gReal[MAX_PADS];
static int gVirt[MAX_PADS];
static const char* gOnly;  // --source
static pid_t gChild;

static void sdl_env(void) {
  // SDL's GUID for a USB evdev device, with the name checksum left at zero,
  // which SDL matches whatever the name.
  const unsigned short w[8] = {0x0003, 0, gVendor, 0, gProduct, 0, VERSION, 0};
  char guid[33];
  for (int i = 0; i < 8; ++i) snprintf(guid + i * 4, 5, "%02x%02x", w[i] & 0xFF, w[i] >> 8);
  char map[512];
  snprintf(map, sizeof map,
           "%s,Held pad,a:b0,b:b1,x:b2,y:b3,leftshoulder:b4,rightshoulder:b5,"
           "back:b6,start:b7,guide:b8,leftstick:b9,rightstick:b10,leftx:a0,lefty:a1,"
           "lefttrigger:a2,rightx:a3,righty:a4,righttrigger:a5,dpup:h0.1,dpright:h0.2,"
           "dpdown:h0.4,dpleft:h0.8,platform:Linux,",
           guid);
  setenv("SDL_GAMECONTROLLERCONFIG", map, 1);
  // Only the made-up pads: the held real ones say nothing anyway, and must
  // not take player 1's place.
  char only[32];
  snprintf(only, sizeof only, "0x%04x/0x%04x", gVendor, gProduct);
  setenv("SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT", only, 1);
  unsetenv("SDL_GAMECONTROLLER_IGNORE_DEVICES");
  setenv("SDL_JOYSTICK_HIDAPI", "0", 1);
}

static int scale(int v, const struct input_absinfo* a, int lo, int hi) {
  if (a->maximum <= a->minimum) return v;
  long long n = (long long)(v - a->minimum) * (hi - lo) / (a->maximum - a->minimum) + lo;
  if (n < lo) n = lo;
  if (n > hi) n = hi;
  return (int)n;
}

// One real event onto the made-up pad. Returns 1 if something was written.
static int pass(int slot, const struct input_event* e) {
  struct Real* r = &gReal[slot];
  int v = gVirt[slot];
  if (e->type == EV_SYN && e->code == SYN_REPORT) return emit(v, EV_SYN, SYN_REPORT, 0) == 0;
  if (e->type == EV_KEY) {
    int c = e->code;
    if (c == KEY_BACK) c = BTN_SELECT;        // older Bluetooth firmware's View
    if (c == KEY_HOMEPAGE) c = BTN_MODE;      // and its Xbox button
    if (c == BTN_TL2) return emit(v, EV_ABS, ABS_Z, e->value ? TRIG_MAX : 0) == 0;
    if (c == BTN_TR2) return emit(v, EV_ABS, ABS_RZ, e->value ? TRIG_MAX : 0) == 0;
    for (size_t i = 0; i < sizeof kKeys / sizeof *kKeys; ++i)
      if (kKeys[i] == c) return emit(v, EV_KEY, c, e->value) == 0;
    return 0;
  }
  if (e->type == EV_ABS) {
    int c = e->code, to = -1, trig = 0;
    if (c == ABS_X || c == ABS_Y) to = c;
    else if (c == ABS_HAT0X || c == ABS_HAT0Y) return emit(v, EV_ABS, c, e->value < 0 ? -1 : e->value > 0) == 0;
    else if (r->bt) {
      if (c == ABS_Z) to = ABS_RX;
      else if (c == ABS_RZ) to = ABS_RY;
      else if (c == ABS_BRAKE) to = ABS_Z, trig = 1;
      else if (c == ABS_GAS) to = ABS_RZ, trig = 1;
    } else {
      if (c == ABS_RX || c == ABS_RY) to = c;
      else if (c == ABS_Z || c == ABS_RZ) to = c, trig = 1;
    }
    if (to < 0) return 0;
    int out = trig ? scale(e->value, &r->abs[c], 0, TRIG_MAX)
                   : scale(e->value, &r->abs[c], STICK_MIN, STICK_MAX);
    return emit(v, EV_ABS, to, out) == 0;
  }
  return 0;
}

// The whole state again, after the kernel dropped events (SYN_DROPPED), or
// on letting go (all up, sticks centred).
static void resync(int slot, int release) {
  struct Real* r = &gReal[slot];
  unsigned long keys[BITS(KEY_CNT)];
  memset(keys, 0, sizeof keys);
  if (!release && r->fd >= 0) ioctl(r->fd, EVIOCGKEY(sizeof keys), keys);
  struct input_event e;
  memset(&e, 0, sizeof e);
  e.type = EV_KEY;
  int codes[] = {BTN_A, BTN_B, BTN_X, BTN_Y, BTN_TL, BTN_TR, BTN_SELECT, BTN_START,
                 BTN_MODE, BTN_THUMBL, BTN_THUMBR, BTN_TL2, BTN_TR2, KEY_BACK, KEY_HOMEPAGE};
  for (size_t i = 0; i < sizeof codes / sizeof *codes; ++i) {
    e.code = codes[i];
    e.value = TEST(codes[i], keys) ? 1 : 0;
    pass(slot, &e);
  }
  e.type = EV_ABS;
  for (int c = 0; c < ABS_CNT; ++c) {
    if (r->abs[c].maximum == r->abs[c].minimum) continue;
    struct input_absinfo a = r->abs[c];
    if (!release && r->fd >= 0) ioctl(r->fd, EVIOCGABS(c), &a);
    e.code = c;
    e.value = release ? (c == ABS_HAT0X || c == ABS_HAT0Y ? 0
                         : (c == ABS_X || c == ABS_Y || (r->bt ? (c == ABS_Z || c == ABS_RZ)
                                                               : (c == ABS_RX || c == ABS_RY)))
                             ? (r->abs[c].minimum + r->abs[c].maximum) / 2
                             : r->abs[c].minimum)
                      : a.value;
    pass(slot, &e);
  }
  emit(gVirt[slot], EV_SYN, SYN_REPORT, 0);
}

static int held(const char* node) {
  for (int i = 0; i < MAX_PADS; ++i)
    if (gReal[i].fd >= 0 && strcmp(gReal[i].node, node) == 0) return 1;
  return 0;
}

static void try_hold(const char* node) {
  if (held(node)) return;
  char path[64];
  snprintf(path, sizeof path, "/dev/input/%s", node);
  if (gOnly && strcmp(gOnly, path) != 0) return;
  int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return;  // not ours to read, or udev has not granted it yet
  struct input_id id;
  char name[128] = "";
  unsigned long ev[BITS(EV_CNT)], keys[BITS(KEY_CNT)], abss[BITS(ABS_CNT)];
  memset(ev, 0, sizeof ev);
  memset(keys, 0, sizeof keys);
  memset(abss, 0, sizeof abss);
  if (ioctl(fd, EVIOCGID, &id) < 0 || ioctl(fd, EVIOCGNAME(sizeof name), name) < 0 ||
      ioctl(fd, EVIOCGBIT(0, sizeof ev), ev) < 0 ||
      ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) < 0 ||
      ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abss), abss) < 0) {
    close(fd);
    return;
  }
  // A game pad: a south button and a stick. Not a made-up one, unless it is
  // named with --source.
  int pad = TEST(EV_KEY, ev) && TEST(EV_ABS, ev) && TEST(BTN_SOUTH, keys) && TEST(ABS_X, abss);
  if (!pad || (!gOnly && id.vendor == gVendor && id.product == gProduct)) {
    close(fd);
    return;
  }
  int slot = -1;
  for (int i = 0; i < MAX_PADS && slot < 0; ++i)
    if (gReal[i].fd < 0) slot = i;
  if (slot < 0) {
    say("no room for %s (%s): more than %d pads", name, node, MAX_PADS);
    close(fd);
    return;
  }
  if (ioctl(fd, EVIOCGRAB, (void*)1) != 0) {
    say("could not hold %s (%s): %s; its presses still reach everything", name, node,
        strerror(errno));
    close(fd);
    return;
  }
  if (gVirt[slot] < 0) {
    char vname[32];
    snprintf(vname, sizeof vname, "Held pad %d", slot + 1);
    gVirt[slot] = make_pad(vname, 0);
    if (gVirt[slot] < 0) {
      say("could not make %s: %s; letting %s go", vname, strerror(errno), name);
      close(fd);  // the grab goes with it
      return;
    }
  }
  struct Real* r = &gReal[slot];
  memset(r, 0, sizeof *r);
  r->fd = fd;
  snprintf(r->node, sizeof r->node, "%s", node);
  snprintf(r->name, sizeof r->name, "%s", name);
  r->bt = !TEST(ABS_RX, abss) && (TEST(ABS_GAS, abss) || TEST(ABS_BRAKE, abss));
  char list[512] = "";
  for (int c = 0; c < ABS_CNT; ++c)
    if (TEST(c, abss)) {
      ioctl(fd, EVIOCGABS(c), &r->abs[c]);
      char b[48];
      snprintf(b, sizeof b, " %#x:%d..%d", c, r->abs[c].minimum, r->abs[c].maximum);
      strncat(list, b, sizeof list - strlen(list) - 1);
    }
  char klist[512] = "";
  for (int c = BTN_MISC; c < KEY_CNT && strlen(klist) < 480; ++c)
    if (TEST(c, keys)) {
      char b[12];
      snprintf(b, sizeof b, " %#x", c);
      strncat(klist, b, sizeof klist - strlen(klist) - 1);
    }
  say("holding %s (%s, %04x:%04x) for Held pad %d, %s layout; keys%s; axes%s", name,
      node, id.vendor, id.product, slot + 1, r->bt ? "Bluetooth" : "xpad", klist, list);
  resync(slot, 0);
}

static void scan(void) {
  DIR* d = opendir("/dev/input");
  if (!d) return;
  struct dirent* e;
  while ((e = readdir(d)))
    if (strncmp(e->d_name, "event", 5) == 0) try_hold(e->d_name);
  closedir(d);
}

static void drop(int slot, const char* why) {
  say("let go of %s (%s): %s", gReal[slot].name, gReal[slot].node, why);
  resync(slot, 1);
  close(gReal[slot].fd);
  gReal[slot].fd = -1;
}

static void forward(int sig) {
  if (gChild > 0) kill(gChild, sig);
}

static int run(char** argv) {
  for (int i = 0; i < MAX_PADS; ++i) gReal[i].fd = gVirt[i] = -1;
  // Player 1's made-up pad from the start, so the program finds it at once
  // and keeps it while a Bluetooth pad sleeps and comes back.
  gVirt[0] = make_pad("Held pad 1", 0);
  if (gVirt[0] < 0) say("could not make Held pad 1 (%s): running without holding", strerror(errno));
  else sdl_env();
  int in = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  if (in >= 0) inotify_add_watch(in, "/dev/input", IN_CREATE | IN_ATTRIB);
  if (gVirt[0] >= 0) scan();  // held before the program starts
  gChild = fork();
  if (gChild == 0) {
    // The program gets none of this process's files: no grab, no made-up pad.
    execvp(argv[0], argv);
    perror("pad-hold: exec");
    _exit(127);
  }
  if (gChild < 0) {
    perror("pad-hold: fork");
    return 1;
  }
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_handler = forward;
  sigaction(SIGTERM, &sa, NULL);
  sigaction(SIGINT, &sa, NULL);
  // Started under nohup, a hang-up stays ignored, for the program too.
  struct sigaction was;
  if (sigaction(SIGHUP, NULL, &was) == 0 && was.sa_handler != SIG_IGN) sigaction(SIGHUP, &sa, NULL);
  say("started %s (pid %d)", argv[0], gChild);
  time_t last_scan = time(NULL);
  for (;;) {
    int st;
    pid_t w = waitpid(gChild, &st, WNOHANG);
    if (w == gChild) {
      say("%s ended (%s %d); letting every pad go", argv[0], WIFEXITED(st) ? "exit" : "signal",
          WIFEXITED(st) ? WEXITSTATUS(st) : WTERMSIG(st));
      return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
    }
    if (gVirt[0] < 0) {  // nothing to hold with: just wait for the program
      usleep(200000);
      continue;
    }
    struct pollfd p[MAX_PADS + 1];
    int slot_of[MAX_PADS + 1], n = 0;
    if (in >= 0) p[n].fd = in, p[n].events = POLLIN, slot_of[n++] = -1;
    for (int i = 0; i < MAX_PADS; ++i)
      if (gReal[i].fd >= 0) p[n].fd = gReal[i].fd, p[n].events = POLLIN, slot_of[n++] = i;
    int k = poll(p, n, 200);
    if (k < 0 && errno != EINTR) break;
    int rescan = time(NULL) - last_scan >= 1;
    for (int j = 0; k > 0 && j < n; ++j) {
      if (!p[j].revents) continue;
      if (slot_of[j] < 0) {
        char buf[4096];
        while (read(in, buf, sizeof buf) > 0) {}
        rescan = 1;
        continue;
      }
      int s = slot_of[j];
      struct input_event ev[64];
      for (;;) {
        ssize_t got = read(gReal[s].fd, ev, sizeof ev);
        if (got < 0 && errno == EAGAIN) break;
        if (got <= 0) {
          drop(s, got == 0 ? "closed" : strerror(errno));
          break;
        }
        for (size_t i = 0; i < got / sizeof *ev; ++i) {
          if (ev[i].type == EV_SYN && ev[i].code == SYN_DROPPED) resync(s, 0);
          else pass(s, &ev[i]);
        }
      }
    }
    if (rescan) {
      scan();
      last_scan = time(NULL);
    }
  }
  return 1;
}

// ---- test source --------------------------------------------------------------

static void press(int fd, const char* what) {
  struct { const char* n; int key; int abs; int on; int off; } t[] = {
      {"A", BTN_A, -1, 1, 0},          {"B", BTN_B, -1, 1, 0},
      {"X", BTN_X, -1, 1, 0},          {"Y", BTN_Y, -1, 1, 0},
      {"START", BTN_START, -1, 1, 0},  {"BACK", BTN_SELECT, -1, 1, 0},
      {"GUIDE", BTN_MODE, -1, 1, 0},   {"LB", BTN_TL, -1, 1, 0},
      {"LT", -1, ABS_BRAKE, 1023, 0},  {"RT", -1, ABS_GAS, 1023, 0},
      {"RX", -1, ABS_Z, 65535, 32768}, {"LX", -1, ABS_X, 65535, 32768},
      {"UP", -1, ABS_HAT0Y, -1, 0},
  };
  for (size_t i = 0; i < sizeof t / sizeof *t; ++i) {
    if (strcmp(t[i].n, what) != 0) continue;
    int type = t[i].key >= 0 ? EV_KEY : EV_ABS, code = t[i].key >= 0 ? t[i].key : t[i].abs;
    emit(fd, type, code, t[i].on);
    emit(fd, EV_SYN, SYN_REPORT, 0);
    usleep(150000);
    emit(fd, type, code, t[i].off);
    emit(fd, EV_SYN, SYN_REPORT, 0);
    say("test source pressed %s", what);
    return;
  }
  say("test source: no such press %s", what);
}

static int test_source(int seconds) {
  int fd = make_pad("pad-hold test source", 1);
  if (fd < 0) {
    perror("pad-hold --test-source");
    return 1;
  }
  // Centre the sticks as the real pad rests.
  int c[] = {ABS_X, ABS_Y, ABS_Z, ABS_RZ};
  for (int i = 0; i < 4; ++i) emit(fd, EV_ABS, c[i], 32768);
  emit(fd, EV_SYN, SYN_REPORT, 0);
  char dev[64] = "";
  ioctl(fd, UI_GET_SYSNAME(sizeof dev), dev);
  say("test source is /sys/devices/virtual/input/%s", dev);
  fflush(stderr);
  int from_stdin = !isatty(0);
  time_t end = time(NULL) + seconds;
  char line[64];
  while (time(NULL) < end) {
    if (from_stdin) {
      if (!fgets(line, sizeof line, stdin)) {
        from_stdin = 0;
        continue;
      }
      line[strcspn(line, "\r\n ")] = 0;
      if (strncmp(line, "WAIT", 4) == 0) sleep(atoi(line + 4) > 0 ? atoi(line + 4) : 1);
      else if (*line) press(fd, line);
    } else {
      sleep(1);
    }
  }
  close(fd);
  return 0;
}

int main(int argc, char** argv) {
  setvbuf(stderr, NULL, _IOLBF, 0);
  static const char kUsage[] =
      "usage: pad-hold [--id VVVV:PPPP] [--source /dev/input/eventN] -- PROGRAM ARGS...\n"
      "         runs PROGRAM and holds every game controller for it alone\n"
      "       pad-hold [--id VVVV:PPPP] --test-source SECONDS\n"
      "         makes a controller to try pad-hold with (see the top of pad-hold.c)\n";
  int i = 1;
  for (; i < argc && strcmp(argv[i], "--") != 0; i += 2) {
    if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
      fputs(kUsage, stdout);
      return 0;
    }
    if (i + 1 >= argc) break;
    if (strcmp(argv[i], "--test-source") == 0) return test_source(atoi(argv[i + 1]));
    if (strcmp(argv[i], "--source") == 0) {
      gOnly = argv[i + 1];
    } else if (strcmp(argv[i], "--id") != 0 ||
               sscanf(argv[i + 1], "%4x:%4x", &gVendor, &gProduct) != 2) {
      break;
    }
  }
  if (i + 1 >= argc || strcmp(argv[i], "--") != 0) {
    fputs(kUsage, stderr);
    return 2;
  }
  return run(argv + i + 1);
}
