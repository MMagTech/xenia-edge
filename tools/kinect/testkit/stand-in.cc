// stand-in: draws a person who isn't there. It makes a recording for
// kinect_playback_path in which one or two drawn people move in front of the
// sensor, so Kinect titles can be tested with no Kinect and nobody in the room.
// Nothing real is in it, so it can be shared, and pictures of a run with it
// show nobody.
//
// Depth and color are written as the sensor sends them. The depth is roughened
// to match a real Kinect 1414 (see Roughen).
//
// build: c++ -std=c++20 -O2 -Wall -o stand-in stand-in.cc
// usage: stand-in --help
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "stand-in-body.h"

using J = BodyJoint;

constexpr int kW = BodyRenderer::kWidth, kH = BodyRenderer::kHeight;
constexpr size_t kPixels = size_t(kW) * kH;
constexpr int kFramesPerSecond = 30;
// The emulator's KinectRecorder::Stream numbers.
constexpr uint32_t kDepthStream = 0, kColorStream = 1;

static const char kHelp[] =
    "usage: stand-in OUT.kinrec [options]\n"
    "\n"
    "Makes a recording of drawn people, to play to a Kinect title with\n"
    "run-title.sh --playback, or with the emulator's kinect_playback_path.\n"
    "\n"
    "  --players N    0, 1 (default) or 2 people. 0 is an empty room\n"
    "  --seconds N    how long, 1 to 600 (default 30). The emulator plays it\n"
    "                 over and over\n"
    "  --moves FILE   one person whose hands do what the file says, to work a\n"
    "                 menu (example-moves.txt explains it)\n"
    "  --joints FILE  write where the head and hands really were (CSV), to\n"
    "                 compare with the emulator's kinect_skeleton_log\n"
    "  --look FILE    write one frame's depth as a picture (PGM), to see what\n"
    "                 the title sees. The nearer, the brighter\n"
    "\n"
    "Without --moves each person sways, points, circles a hand and swings "
    "both\n"
    "arms, and the end joins the beginning. A second takes about 22 MB.\n";

[[noreturn]] static void Die(const std::string& text) {
  fprintf(stderr, "stand-in: %s\n", text.c_str());
  exit(2);
}
[[noreturn]] static void DieOnFile(const std::string& path) {
  fprintf(stderr, "stand-in: %s: %s\n", path.c_str(), strerror(errno));
  exit(1);
}
static FILE* Open(const std::string& path, const char* mode) {
  FILE* file = fopen(path.c_str(), mode);
  if (!file) {
    DieOnFile(path);
  }
  return file;
}
static void Close(FILE* file, const std::string& path) {
  const bool failed = ferror(file) != 0;
  if (fclose(file) || failed) {
    DieOnFile(path);
  }
}

// 0 before `from`, 1 after `to`, and smoothly from one to the other.
static float Smooth(float t, float from, float to) {
  if (t >= to) {
    return 1.f;
  }
  if (t <= from) {
    return 0.f;
  }
  const float x = (t - from) / (to - from);
  return x * x * (3 - 2 * x);
}

// The arm as two bones from shoulder to hand, the elbow toward `pole`.
static void PlaceArm(Body& b, J shoulder, J elbow, J wrist, J hand,
                     const Vec3& target, const Vec3& pole) {
  constexpr float kUpper = 0.30f, kFore = 0.25f, kHand = 0.08f;
  constexpr float kLower = kFore + kHand;
  constexpr float kReach = (kUpper + kLower) * 0.98f;
  const Vec3 from = b[shoulder];
  Vec3 way = target - from;
  float length = way.Length();
  if (length > kReach) {
    way = way * (kReach / length);
    length = kReach;
  }
  const Vec3 dir = way.Normalized();
  const float along =
      (kUpper * kUpper - kLower * kLower + length * length) / (2 * length);
  const float out = std::sqrt(std::fmax(0.f, kUpper * kUpper - along * along));
  const Vec3 side = (pole - dir * pole.Dot(dir)).Normalized();
  b[elbow] = from + dir * along + side * out;
  const Vec3 fore = (from + way - b[elbow]).Normalized();
  b[wrist] = b[elbow] + fore * kFore;
  b[hand] = b[wrist] + fore * kHand;
}

// What a hand does from a second on, until its next one.
struct Move {
  enum class Kind { kRest, kWave, kPoint, kGuide };
  float second = 0.f;
  Kind kind = Kind::kRest;
  Vec3 at;             // kPoint: out to that side, up, and toward the sensor.
  float takes = 0.6f;  // Seconds to get there.
};
struct Moves {
  std::vector<Move> right, left;
};

static Moves ReadMoves(const std::string& path) {
  Moves moves;
  FILE* file = Open(path, "r");
  char line[256];
  for (int number = 1; fgets(line, sizeof(line), file); ++number) {
    const std::string where = path + ", line " + std::to_string(number) + ": ";
    char hand[16], kind[16];
    int used = 0;
    Move move;
    const size_t text = strspn(line, " \t\r\n");
    if (!line[text] || line[text] == '#') {
      continue;
    }
    if (sscanf(line, "%f %15s %15s%n", &move.second, hand, kind, &used) != 3) {
      Die(where + "wants SECOND HAND MOVE");
    }
    const bool is_left = !strcmp(hand, "left");
    if (!is_left && strcmp(hand, "right")) {
      Die(where + "the hand is right or left, not " + hand);
    }
    const char* rest = line + used;
    used = 0;
    if (!strcmp(kind, "point")) {
      move.kind = Move::Kind::kPoint;
      if (sscanf(rest, "%f %f %f%n", &move.at.x, &move.at.y, &move.at.z,
                 &used) != 3) {
        Die(where + "point wants OUT UP FORWARD, in meters");
      }
      rest += used;
    } else if (!strcmp(kind, "wave") && !is_left) {
      move.kind = Move::Kind::kWave;
    } else if (!strcmp(kind, "guide") && is_left) {
      move.kind = Move::Kind::kGuide;
    } else if (strcmp(kind, "rest")) {
      Die(where + "no such move for the " + hand + " hand: " + kind);
    }
    used = 0;
    if (sscanf(rest, "%f%n", &move.takes, &used) == 1) {
      rest += used;
    }
    rest += strspn(rest, " \t\r\n");
    if ((*rest && *rest != '#') || !(move.takes > 0.f) ||
        !(move.second >= 0.f)) {
      line[strcspn(line, "\r\n")] = 0;
      Die(where + "can't make sense of: " + line);
    }
    std::vector<Move>& list = is_left ? moves.left : moves.right;
    if (!list.empty() && move.second <= list.back().second) {
      Die(where + "each hand's moves go in the order of their seconds");
    }
    // Hands hang until they are told something.
    if (list.empty() && move.second > 0.f) {
      list.push_back(Move());
    }
    list.push_back(move);
  }
  Close(file, path);
  if (moves.right.empty() && moves.left.empty()) {
    Die(path + " has no moves in it");
  }
  return moves;
}

// Where a move has the hand, from its shoulder. `s` is 1 for the person's
// left, which is at +x, and -1 for their right.
static Vec3 HandOf(const Move& move, float t, float s) {
  switch (move.kind) {
    case Move::Kind::kPoint:
      return Vec3(s * move.at.x, move.at.y, -move.at.z);
    case Move::Kind::kWave: {
      // The elbow out and a little down, the forearm up. 2.1 m/s at its
      // fastest, as people wave: the console's dashboard took one slower wave
      // in three.
      const float a = 0.60f * std::sin(2 * kPi * 1.7f * t);
      return Vec3(s * (0.20f + 0.33f * std::sin(a)),
                  -0.12f + 0.33f * std::cos(a), -0.20f);
    }
    case Move::Kind::kGuide:
      // Straight out to the side and 45 degrees down: the Guide gesture.
      return Vec3(s * 0.437f, -0.437f, 0.f);
    case Move::Kind::kRest:
      break;
  }
  return Vec3(s * 0.12f, -0.58f, -0.04f);
}

static Vec3 MovedHand(const std::vector<Move>& list, float t, float s) {
  if (list.empty()) {
    return HandOf(Move(), t, s);
  }
  size_t i = 0;
  while (i + 1 < list.size() && list[i + 1].second <= t) {
    ++i;
  }
  const Vec3 now = HandOf(list[i], t, s);
  if (!i) {
    return now;
  }
  const float m = Smooth(t, list[i].second, list[i].second + list[i].takes);
  return HandOf(list[i - 1], t, s) * (1 - m) + now * m;
}

// The hand of a person left to themselves: at rest, then the right one up in
// front as over a menu, then both arms swinging as in a jump or a throw.
static Vec3 FreeHand(float t, float loop, bool left) {
  const float s = left ? 1.f : -1.f;
  const float w = 2 * kPi / loop;
  const Vec3 rest(0.12f * s, -0.58f,
                  -0.04f + 0.05f * std::sin(8 * w * t + (left ? 0 : kPi)));
  // Circling, slowly and then quickly.
  const float k = t < loop * 0.4f ? 12.f : 30.f;
  const Vec3 point(0.10f * s + 0.16f * std::cos(k * w * t),
                   0.05f + 0.16f * std::sin(k * w * t), -0.42f);
  const float u =
      -1.2f + 2.4f * (0.5f + 0.5f * std::sin(20 * w * t + (left ? 0 : 0.8f)));
  const Vec3 swing(0.56f * s * std::cos(u), 0.56f * std::sin(u), -0.15f);
  const float up = left ? 0.f
                        : Smooth(t, loop * .17f, loop * .20f) -
                              Smooth(t, loop * .57f, loop * .60f);
  const float big =
      Smooth(t, loop * .62f, loop * .65f) - Smooth(t, loop * .90f, loop * .94f);
  return rest * (1 - up - big) + point * up + swing * big;
}

// A person at a moment. Their swaying repeats with the loop, so that it has no
// jump in it.
static Body Pose(const Vec3& place, float phase, float t, float loop,
                 const Moves* moves) {
  const float w = 2 * kPi / loop;
  // Steadier with moves, so that a hand gets where it was sent.
  const float sway = moves ? 0.02f : 0.05f, tip = moves ? 0.01f : 0.03f;
  const Vec3 hip(sway * std::sin(3 * w * t + phase),
                 0.93f + 0.01f * std::sin(6 * w * t + phase), 0.f);
  const Vec3 lean(tip * std::sin(3 * w * t + phase + 0.5f), 0.f, 0.f);
  Body b;
  b[J::kHipCenter] = hip;
  b[J::kSpine] = hip + Vec3(0, 0.12f, 0) + lean * 0.3f;
  b[J::kShoulderCenter] = hip + Vec3(0, 0.50f, 0) + lean;
  b[J::kHead] = b[J::kShoulderCenter] + Vec3(0, 0.20f, -0.02f) + lean * 0.4f;
  for (const bool left : {true, false}) {
    const float s = left ? 1.f : -1.f;
    const J shoulder = left ? J::kShoulderLeft : J::kShoulderRight;
    const J hip_side = left ? J::kHipLeft : J::kHipRight;
    const J ankle = left ? J::kAnkleLeft : J::kAnkleRight;
    b[shoulder] = b[J::kShoulderCenter] + Vec3(0.18f * s, -0.04f, 0);
    b[hip_side] = hip + Vec3(0.09f * s, -0.04f, 0);
    b[left ? J::kFootLeft : J::kFootRight] = Vec3(0.17f * s, 0.035f, -0.12f);
    b[ankle] = Vec3(0.16f * s, 0.08f, 0);
    b[left ? J::kKneeLeft : J::kKneeRight] =
        (b[hip_side] + b[ankle]) * 0.5f + Vec3(0.01f * s, 0, -0.04f);
    const Vec3 hand = moves ? MovedHand(left ? moves->left : moves->right, t, s)
                            : FreeHand(t, loop, left);
    PlaceArm(b, shoulder, left ? J::kElbowLeft : J::kElbowRight,
             left ? J::kWristLeft : J::kWristRight,
             left ? J::kHandLeft : J::kHandRight, b[shoulder] + hand,
             Vec3(0.5f * s, -1.f, 0.35f));
  }
  for (Vec3& joint : b.joints) {
    joint = joint + place;
  }
  return b;
}

// Makes clean depth as rough as a real sensor's, by numbers measured with a
// Kinect 1414 in a room with nobody in it: away from edges about 3 readings in
// 10 change by a step from one frame to the next and 2 to 3 percent are
// missing. Within two pixels of an edge about a quarter are missing, coming and
// going, and 7 percent read as what is beside them. Hair and clothes weren't
// measured.
class Rough {
 public:
  void Roughen(std::vector<uint16_t>& raw) {
    clean_ = raw;
    for (int y = 0; y < kH; ++y) {
      for (int x = 0; x < kW; ++x) {
        const int n = y * kW + x;
        const uint16_t v = clean_[n];
        if (v >= 1084) {
          continue;
        }
        bool edge = false;
        for (const int k : {-2, 2, -2 * kW, 2 * kW}) {
          const int m = n + k;
          if (m >= 0 && m < int(kPixels)) {
            edge |= std::abs(int(clean_[m]) - int(v)) > 6;
          }
        }
        // The chance to go missing, and to come back.
        const float off = edge ? .083f : .0077f, on = edge ? .21f : .30f;
        const float r = unit_(random_);
        missing_[n] = missing_[n] ? r >= on : r < off;
        if (missing_[n]) {
          raw[n] = 2047;
          continue;
        }
        const float q = unit_(random_);
        if (edge && q < .07f) {
          const int m = n + int(random_() % 7) - 3;
          if (m >= 0 && m < int(kPixels) && clean_[m] < 1084) {
            raw[n] = clean_[m];
          }
        } else if (v > 1 && v < 1080) {
          raw[n] = uint16_t(v + (q > .92f) - (q > .84f && q <= .92f));
        }
      }
    }
  }
  uint32_t Random() { return uint32_t(random_()); }

 private:
  // Always the same seed: a recording comes out the same every time.
  std::mt19937 random_{360};
  std::uniform_real_distribution<float> unit_{0.f, 1.f};
  std::vector<uint16_t> clean_;
  std::vector<uint8_t> missing_ = std::vector<uint8_t>(kPixels);
};

static void WriteFrame(FILE* file, const std::string& path, uint32_t stream,
                       uint32_t ms, const std::vector<uint8_t>& data) {
  const uint32_t header[3] = {stream, ms, uint32_t(data.size())};
  if (fwrite(header, sizeof(header), 1, file) != 1 ||
      fwrite(data.data(), 1, data.size(), file) != data.size()) {
    DieOnFile(path);
  }
}

static void WriteLook(const std::string& path,
                      const std::vector<uint16_t>& raw) {
  FILE* file = Open(path, "wb");
  fprintf(file, "P5 %d %d 255\n", kW, kH);
  for (const uint16_t v : raw) {
    const int mm = KinectRawDepthToMillimeters(v);
    fputc(mm ? 255 - std::min(250, mm / 20) : 0, file);
  }
  Close(file, path);
}

static int Number(const char* option, const char* text, int from, int to) {
  char* end;
  const long value = strtol(text, &end, 10);
  if (end == text || *end || value < from || value > to) {
    Die(std::string(option) + " takes a whole number, " + std::to_string(from) +
        " to " + std::to_string(to));
  }
  return int(value);
}

int main(int argc, char** argv) {
  std::string out, moves_path, joints_path, look_path;
  int players = 1, seconds = 30;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--help" || a == "-h") {
      fputs(kHelp, stdout);
      return 0;
    }
    if (a.empty() || a[0] != '-') {
      if (!out.empty()) {
        Die("one recording at a time (see --help)");
      }
      out = a;
      continue;
    }
    if (a != "--players" && a != "--seconds" && a != "--moves" &&
        a != "--joints" && a != "--look") {
      Die("unknown option " + a + " (see --help)");
    }
    if (++i == argc) {
      Die(a + " needs a value");
    }
    if (a == "--players") {
      players = Number("--players", argv[i], 0, 2);
    } else if (a == "--seconds") {
      seconds = Number("--seconds", argv[i], 1, 600);
    } else {
      (a == "--moves"    ? moves_path
       : a == "--joints" ? joints_path
                         : look_path) = argv[i];
    }
  }
  if (out.empty()) {
    fputs(kHelp, stderr);
    return 2;
  }
  Moves moves;
  if (!moves_path.empty()) {
    if (players != 1) {
      Die("--moves is for one person");
    }
    moves = ReadMoves(moves_path);
    for (const auto* list : {&moves.right, &moves.left}) {
      if (!list->empty() && list->back().second >= float(seconds)) {
        Die("the last move comes at or after the end (see --seconds)");
      }
    }
  }

  FILE* file = Open(out, "wb");
  FILE* joints = joints_path.empty() ? nullptr : Open(joints_path, "w");
  if (joints) {
    fputs(
        "ms,player,head_x,head_y,head_z,hand_l_x,hand_l_y,hand_l_z,"
        "hand_r_x,hand_r_y,hand_r_z\n",
        joints);
  }
  BodyRenderer renderer;
  renderer.SetCamera(0.85f, 0.f);
  constexpr float kHeight = 1.7f;
  std::vector<uint16_t> room(kPixels), raw(kPixels);
  std::vector<uint8_t> depth(kPixels * 11 / 8), color(kPixels);
  renderer.Render(nullptr, 0, kHeight, room.data());
  Rough rough;
  const int frames = seconds * kFramesPerSecond;
  for (int i = 0; i < frames; ++i) {
    const uint32_t ms = uint32_t(i * 1000.0 / kFramesPerSecond);
    const float t = float(i) / kFramesPerSecond;
    // Alone in the middle; together, side by side.
    Body bodies[2];
    for (int p = 0; p < players; ++p) {
      const Vec3 place = players == 1 ? Vec3(0, 0, 2.3f)
                         : p == 0     ? Vec3(-0.62f, 0, 2.3f)
                                      : Vec3(0.62f, 0, 2.6f);
      bodies[p] = Pose(place, p * 2.1f, t, float(seconds),
                       moves_path.empty() ? nullptr : &moves);
      if (joints) {
        fprintf(joints, "%u,%d", ms, p);
        for (const J joint : {J::kHead, J::kHandLeft, J::kHandRight}) {
          const Vec3& v = bodies[p][joint];
          fprintf(joints, ",%.4f,%.4f,%.4f", v.x, v.y, v.z);
        }
        fputc('\n', joints);
      }
    }
    renderer.Render(bodies, size_t(players), kHeight, raw.data());
    // Color is only light people before a dark wall.
    for (size_t n = 0; n < kPixels; ++n) {
      color[n] = uint8_t((raw[n] != room[n] ? 150 : 90) + (rough.Random() & 7));
    }
    rough.Roughen(raw);
    PackKinectDepth(raw.data(), depth.data());
    WriteFrame(file, out, kDepthStream, ms, depth);
    WriteFrame(file, out, kColorStream, ms, color);
    if (!look_path.empty() && i == frames / 3) {
      WriteLook(look_path, raw);
    }
  }
  if (joints) {
    Close(joints, joints_path);
  }
  Close(file, out);
  printf("%s: %d %s, %d seconds\n", out.c_str(), players,
         players == 1 ? "person" : "people", seconds);
  return 0;
}
