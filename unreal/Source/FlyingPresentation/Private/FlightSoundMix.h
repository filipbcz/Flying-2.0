#pragma once

// Device-rate stereo mixer. No UObjects, locks, buffer growth or game-frame clock in the DSP.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace FlightSound
{
struct Controls
{
  float rpm = 0, powerHP = 0, throttle = 0, combustion = 0, starter = 0;
  float air = 0, roll = 0, pavement = 0, brake = 0, bumps = 0, gust = 0;
  float wind = 0, rain = 0, snow = 0, nearGround = 0, daylight = 0, outside = 0;
  // Monotonic event numbers also cover edges shorter than one audio callback.
  unsigned contact = 0, switchEvent = 0, servo = 0, cutoff = 0;
  float impact = 0, switchPitch = 1, switchSide = 0;
};

class Mixer
{
  static float unit(float x)
  {
    return std::clamp(x, 0.f, 1.f);
  }
  static float blend(float a, float b, float t)
  {
    return a + (b - a) * t;
  }
  static float ease(float &v, float t, float k)
  {
    return v += (t - v) * k;
  }
  static float limit(float x)
  {
    // Smooth knee above the normal working range, leaving room for thunder.
    const float d = std::max(0.f, std::abs(x) - .54f);
    return std::copysign(std::min(std::abs(x), .54f) + d / (1.f + 3.3f * d), x);
  }
  struct Pole
  {
    float z = 0, k;
    Pole(float rate, float hz) : k(1 - std::exp(-6.2831853f * hz / rate))
    {
    }
    float operator()(float x)
    {
      return ease(z, x, k);
    }
  };
  struct Band
  {
    float a, b, c, z1 = 0, z2 = 0, x1 = 0, x2 = 0;
    Band(float rate, float hz, float width)
    {
      const float radius = std::exp(-3.14159265f * width / rate);
      a = 2 * radius * std::cos(6.2831853f * hz / rate);
      b = -radius * radius;
      c = (1 + b) * .5f;
    }
    float operator()(float x)
    {
      const float y = c * (x - x2) + a * z1 + b * z2;
      z2 = z1;
      z1 = y;
      x2 = x1;
      x1 = x;
      return y;
    }
  };
  uint32_t seed = 0x493b7181u;
  float random()
  {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return float(seed >> 8) * (2.f / 16777216.f) - 1.f;
  }
  const float dt, fast, slow, decay, slap, tick, tap, thunk, rattle;
  float crank = .99f, piston = 0, wake = 0, spool = 0, scatter = 1, nextCycle = 1, idleDrift = 0;
  float cranking = 0, shutdown = 0, kick = 0, spring = 0, key = 0, keyTone = 0, keyPan = 0;
  float motorTime = 0, leafTime = .22f, chirpTime = 0, chirpPhase = 0, chirpPitch = 0, chirpPan = 0;
  int cylinder = 0;
  Controls state;
  Pole intake, whirr, prop, caseLP, caseHP, rumble, rustle, gustLP, tiny, buffeting;
  Band pipe, block, throat, valves, propBass, panel, tyre, hinge, gear, latch, ignition;
  struct Channel
  {
    Pole flow, low, storm, dc;
    Band droplet;
    float drop = 0;
    float reflection[512]{};
    unsigned cursor = 0, delay;
    Channel(float rate, float roof, float seconds)
        : flow(rate, 1900), low(rate, 265), storm(rate, 4400), dc(rate, 24), droplet(rate, roof, 510),
          delay(std::clamp(unsigned(rate * seconds), 1u, 511u))
    {
    }
  } l, r;

public:
  explicit Mixer(float rate)
      : dt(1 / rate), fast(1 - std::exp(-dt / .019f)), slow(1 - std::exp(-dt / .075f)),
        decay(std::exp(-dt / .0028f)), slap(std::exp(-dt / .00095f)), tick(std::exp(-dt / .006f)),
        tap(std::exp(-dt / .012f)), thunk(std::exp(-dt / .074f)), rattle(std::exp(-dt / .125f)),
        intake(rate, 590), whirr(rate, 1480), prop(rate, 420), caseLP(rate, 690), caseHP(rate, 65),
        rumble(rate, 156), rustle(rate, 1450), gustLP(rate, 4), tiny(rate, 7600), buffeting(rate, 85),
        pipe(rate, 104, 75), block(rate, 184, 96), throat(rate, 352, 150), valves(rate, 1180, 620),
        propBass(rate, 84, 85), panel(rate, 146, 49), tyre(rate, 320, 170), hinge(rate, 515, 95),
        gear(rate, 78, 56), latch(rate, 1930, 780), ignition(rate, 795, 230), l(rate, 1980, .0021f),
        r(rate, 2740, .0034f)
  {
  }

  void render(const Controls &target, float *out, int frames)
  {
    if (target.switchEvent != state.switchEvent)
    {
      state.switchEvent = target.switchEvent;
      key = 1;
      keyTone = target.switchPitch;
      keyPan = target.switchSide;
    }
    if (target.contact != state.contact)
    {
      state.contact = target.contact;
      kick = target.impact;
    }
    if (target.servo != state.servo)
    {
      state.servo = target.servo;
      motorTime = .76f;
    }
    if (target.cutoff != state.cutoff)
    {
      state.cutoff = target.cutoff;
      shutdown = 1;
    }
    for (int i = 0; i < frames; ++i)
    {
      const float rpm = ease(state.rpm, target.rpm, fast);
      const float speed = unit(rpm / 2700);
      const float idle = unit((1180 - rpm) / 540);
      const float burn = ease(state.combustion, target.combustion, fast);
      const float start = ease(cranking, target.starter, fast);
      const float load = unit(ease(state.powerHP, target.powerHP, slow) / 160);
      const float throttle = ease(state.throttle, target.throttle, slow);
      const float ext = ease(state.outside, target.outside, slow);
      const float air = unit(ease(state.air, target.air, slow) / 78);
      const float wheels = unit(ease(state.roll, target.roll, fast) / 23);
      const float road = ease(state.pavement, target.pavement, slow);
      const float brake = ease(state.brake, target.brake, fast);
      const float gust = unit(ease(state.gust, target.gust, slow) * .65f);
      const float bumps = unit(ease(state.bumps, target.bumps, fast));
      const float wind = unit(ease(state.wind, target.wind, slow) / 13);
      const float wet = unit(ease(state.rain, target.rain, slow) / 17);
      const float snow = ease(state.snow, target.snow, slow);
      const float ground = ease(state.nearGround, target.nearGround, slow);
      const float day = ease(state.daylight, target.daylight, slow);
      const float n = random(), turbulence = random(), grit = random();
      const float swell = std::clamp(gustLP(n) * 36.f, -.85f, .85f);

      // Four unequal combustion events per two crank rotations. A two-bladed
      // propeller shares that cadence even when windmilling without ignition.
      crank += dt * rpm / 30 * (1 + idle * idleDrift + .009f * swell);
      if (crank >= nextCycle)
      {
        crank -= nextCycle;
        cylinder = (cylinder + 1) & 3;
        static constexpr float balance[4] = {1.f, .87f, .95f, .81f};
        idleDrift = .56f * idleDrift + .034f * random();
        nextCycle = 1 + (.015f + .041f * idle) * random();
        scatter = balance[cylinder] * (1 + (.125f + .18f * idle) * random());
        piston = scatter * burn;
        wake = 1 + .09f * random();
      }
      piston *= decay;
      wake *= slap;
      const float force = .53f + .29f * throttle + .63f * load;
      const float ripple = unit(rpm / 400);
      const float exhaust = piston * (1 + .35f * turbulence);
      const float intakeNoise = intake(grit);
      const float wash = whirr(n);
      const float flow = prop(turbulence);
      const float induction = burn * (.08f + throttle * .42f) * intakeNoise;
      const float combustion = (exhaust + induction) * force;
      const float gritNoise = valves((piston + .13f * speed) * grit);
      const float motor = (.7f - .42f * speed) * pipe(combustion) + .32f * block(combustion) +
                          .27f * throat(combustion) + .14f * combustion + .26f * gritNoise;
      const float blade = propBass(wake * (1 + .53f * wash));
      const float rotating = ripple * (.09f + .58f * speed * speed + .19f * load) *
                             (.47f * blade + .61f * flow + .18f * wash + .48f * wake * wash);
      // Starter reduction gear, compression strokes and the final uneven rundown.
      spool += dt * (172 + std::min(730.f, rpm) * .86f + 9 * swell);
      if (spool >= 1)
        spool -= 1;
      const float drive = ignition(start * (.38f * wash + .21f * (spool - .5f)) + .12f * shutdown * grit);
      const float turn =
          drive + start * (.32f * flow + .19f * blade) + shutdown * (.23f * flow + .12f * blade);
      shutdown *= rattle;
      const float engine = motor + rotating + turn;
      const float muffled = caseLP(engine);
      const float structure = panel((combustion + blade * .33f) * ripple + .15f * grit * bumps);
      const float cabin = .73f * muffled - .24f * caseHP(muffled) + .16f * structure;
      const float powertrain = blend(cabin, engine * .88f, ext);

      const float grass = rumble(grit);
      const float tread = tyre(n);
      const float rolling = wheels * blend(.79f * grass + .12f * wash + .17f * tread,
                                           .32f * grass + .15f * tread + .033f * wash, road);
      const float bump =
          gear(kick * (1.9f * n + .57f) + wheels * grit * (1 - .59f * road) * (.65f + brake * .25f));
      const float landing = kick * (.35f * flow + .20f * wash) + 1.32f * bump;
      spring = std::max(spring * rattle, kick);
      kick *= thunk;
      const float stress = bumps * .35f + spring * .61f + wheels * (1 - road) * .19f + gust * air * .15f;
      const float flex = hinge(stress * (.5f + .45f * swell) * turbulence + .13f * grit * key);
      const float button = key * (.12f * tiny(grit) + .32f * latch(n) * keyTone + .12f * wash);
      key *= tick;
      motorTime = std::max(0.f, motorTime - dt);
      const float flapMotor = unit(std::min(.76f - motorTime, motorTime) * 23) * (.06f * wash + .13f * tread);
      const float chassis = rolling + landing + (1 - .83f * ext) * (flex + flapMotor);
      const float ambient = ground * (1 - unit(rpm / 760)) * (1 - wet) * (1 - .9f * snow);
      const float breeze = (.024f + .065f * wind) * (.82f + .36f * swell) * ground;
      const float stream = (air * air * .59f + air * .12f) * (1 + .22f * swell + .38f * gust);
      const float slip = buffeting(n) * (stream * 1.3f + breeze);
      const float leaves = rustle(grit) * breeze;
      // Sparse, randomly timed trills, outside the cabin and close to terrain.
      leafTime -= dt;
      if (leafTime <= 0)
      {
        chirpTime = day > .5f ? .43f : .24f;
        leafTime = day > .5f ? 3.5f + 2.3f * random() : 1.25f + .72f * random();
        chirpPitch = (day > .5f ? 2560 : 3850) + 520 * random();
        chirpPan = .8f * random();
      }
      float wildlife = 0;
      if (chirpTime > 0 && ambient > .001f)
      {
        const float u = chirpTime * (day > .5f ? 6.6f : 19.f);
        const float t = u - std::floor(u);
        const float env = unit(t * 9) * unit((.74f - t) * 5) * unit(chirpTime * 40);
        chirpPhase += dt * chirpPitch * (1 + day * (.32f * t - .17f * t * t + .06f * std::floor(u)));
        chirpPhase -= std::floor(chirpPhase);
        wildlife = std::sin(6.2831853f * chirpPhase) * env * ambient * (.006f + day * .009f);
      }
      chirpTime -= dt;
      auto channel = [&](Channel &c, float side) {
        const float local = random();
        const float hiss = c.flow(local), roar = c.low(local);
        const float airflow =
            slip + (.66f * roar + .18f * hiss) * stream + ext * (.17f * hiss + .029f * local) * stream;
        const float weather = c.storm(random());
        if (random() + 1 < dt * wet * (220 + air * 440))
          c.drop = .24f + .19f * random();
        c.drop *= tap;
        const float roof = c.droplet(c.drop * local);
        const float showers =
            (wet * (.12f * weather + .13f * hiss) + roof * (1 - .74f * ext)) * (1 - .91f * snow);
        const float nature =
            (leaves + .44f * breeze * hiss + wildlife * (1 + side * chirpPan)) * (.36f + .64f * ext);
        // First reflections from the two cabin walls arrive at slightly different times.
        const float echo = c.reflection[c.cursor];
        c.reflection[c.cursor] = muffled + .18f * echo;
        if (++c.cursor >= c.delay)
          c.cursor = 0;
        const float mix = powertrain + (.16f - .13f * ext) * echo + chassis + airflow + showers + nature +
                          button * (1 + side * keyPan) * (1 - .94f * ext);
        return limit(mix - c.dc(mix));
      };
      *out++ = channel(l, -1);
      *out++ = channel(r, 1);
    }
  }
};
} // namespace FlightSound
