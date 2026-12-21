// kinect-light: sets the light on the front of a Kinect for Xbox 360 (model
// 1414). For after an emulator that was killed and couldn't put it out.
//
// It is the light only. The camera and its infrared projector go dark when a
// Kinect title is started and closed the normal way, or when the Kinect is
// unplugged for a moment.
//
// build: cc -O2 -Wall -o kinect-light kinect-light.c -lusb-1.0
// usage: kinect-light 0|1|2|3|4
//          0 off, 1 green, 2 red, 3 yellow, 4 blinking green (what it shows
//          by itself while nothing drives it)
#include <libusb-1.0/libusb.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char** argv) {
  if (argc != 2 || strlen(argv[1]) != 1 || argv[1][0] < '0' || argv[1][0] > '4') {
    const int help = argc == 2 && strcmp(argv[1], "--help") == 0;
    fputs("usage: kinect-light 0|1|2|3|4\n"
          "  0 off, 1 green, 2 red, 3 yellow, 4 blinking green\n",
          help ? stdout : stderr);
    return help ? 0 : 2;
  }
  if (libusb_init(NULL) != 0) {
    fputs("kinect-light: no libusb\n", stderr);
    return 1;
  }
  // The motor, which also has the light.
  libusb_device_handle* motor = libusb_open_device_with_vid_pid(NULL, 0x045E, 0x02B0);
  if (!motor) {
    fputs("kinect-light: no Kinect motor, or no permission to open it\n", stderr);
    libusb_exit(NULL);
    return 1;
  }
  const int sent = libusb_control_transfer(motor, 0x40, 0x06, (unsigned short)(argv[1][0] - '0'),
                                           0, NULL, 0, 1000);
  if (sent < 0) fprintf(stderr, "kinect-light: %s\n", libusb_error_name(sent));
  libusb_close(motor);
  libusb_exit(NULL);
  return sent < 0;
}
