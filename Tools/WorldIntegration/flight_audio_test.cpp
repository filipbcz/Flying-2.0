#include "../../unreal/Source/FlyingPresentation/Private/FlightSoundMix.h"
#include <fstream>
#include <string>

// Render an accelerated demonstration plus one-variable comparisons with identical seeds.
int main(int argc, char **argv)
{
  if (argc != 2)
    return 1;
  const std::string folder = argv[1];
  using namespace FlightSound;
  for (int rate : {44100, 48000})
  {
    std::ofstream file(folder + "/sound-" + std::to_string(rate) + ".f32", std::ios::binary);
    auto render = [&](Mixer &mix, const Controls &params) {
      float pcm[960];
      mix.render(params, pcm, rate / 100);
      file.write(reinterpret_cast<const char *>(pcm), 2 * rate / 100 * sizeof(float));
    };
    Mixer mix{float(rate)};
    Controls c;
    for (int i = 0; i < 2400; ++i)
    {
      float t = i * .01f;
      auto ramp = [t](float a, float b) { return std::clamp((t - a) / (b - a), 0.f, 1.f); };
      c.nearGround = 1 - ramp(9, 11) + ramp(16, 18);
      c.daylight = t < 21;
      c.wind = 3;
      c.outside = t >= 10 && t < 14;
      c.rain = 12 * (ramp(14, 15) - ramp(17, 18));
      c.combustion = t >= 2.1f && t < 20;
      c.starter = t >= 1.4f && t < 2.2f;
      c.rpm = 250 * ramp(1.4f, 2) + 570 * ramp(2, 2.4f) + 1600 * ramp(4.5f, 7.5f) - 1500 * ramp(16, 18) -
              920 * ramp(20, 21);
      c.throttle = .1f + .9f * (ramp(4.4f, 7) - ramp(15, 17));
      c.powerHP = c.combustion * (7 + 126 * (ramp(4.6f, 7.4f) - ramp(15, 17)));
      c.roll = 22 * (ramp(5, 9) - ramp(9, 9.1f) + ramp(18, 18.1f) - ramp(18.1f, 20));
      c.air = 49 * (ramp(5, 12) - .5f * ramp(15, 18) - .5f * ramp(18, 20));
      if (i == 70 || i == 137 || i == 1999 || i == 2180)
      {
        ++c.switchEvent;
        c.switchPitch = i == 70 ? .6f : 1.4f;
        c.switchSide = i == 70 ? .36f : -.3f;
      }
      if (i == 1800)
      {
        ++c.contact;
        c.impact = .85f;
      }
      if (i == 2000)
        ++c.cutoff;
      if (i == 1580)
        ++c.servo;
      render(mix, c);
    }
    for (int test = 0; test < 16; ++test)
    {
      Mixer solo{float(rate)};
      Controls p;
      if (test < 5)
      {
        p.rpm = test == 0 ? 810 : 2400;
        p.throttle = test == 0 ? .1f : .95f;
        p.combustion = 1;
        p.powerHP = test == 0 ? 6 : test == 1 ? 23 : 130;
        p.outside = test == 3;
        if (test == 4)
          p.throttle = .15f;
      }
      if (test == 5 || test == 6)
      {
        p.roll = 17;
        p.pavement = test == 6;
      }
      if (test == 7 || test == 8)
      {
        p.rain = 12;
        p.snow = test == 8;
      }
      if (test == 9)
        p.air = 60;
      if (test == 10)
        p.switchEvent = 1;
      if (test == 11)
      {
        p.contact = 1;
        p.impact = .85f;
      }
      if (test == 12)
        p.starter = 1;
      if (test == 13)
        p.bumps = 1;
      if (test == 14)
      {
        p.nearGround = 1;
        p.daylight = 1;
      }
      for (int i = 0; i < 100; ++i)
        render(solo, p);
    }
    if (!file.good())
      return 2;
  }
}
