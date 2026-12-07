/*
  Prank noise maker  -  ATtiny402  -  megaTinyCore
  Rebuilt from a disassembly of the original firmware.hex

  Arduino IDE settings
    Board ........ ATtiny402/202 (megaTinyCore)
    Clock ........ 5 MHz internal   (original ran 20 MHz osc / 4 = 5 MHz) - wait... is that true?
    millis timer . any / disabled   (this sketch does NOT use millis()/delay(); like
                                     the original it uses busy-wait delays. RTC must
                                     stay free: it is the 1 s tick)
    attachInterrupt() ........ enabled (default)
    Programmer ... SerialUPDI

  Wiring
    PA2 (pin 5) -> speaker +        (PA2 output is hardware-inverted)
    PA1 (pin 4) -> speaker -
    PA6 (pin 2) -> button to GND    (internal pull-up)

  How the bridge drive works (same as the original)
    TCA0 is put in 16-bit single-slope PWM. CMP1 -> WO1 (PA1), CMP2 -> WO2 (PA2).
    Both compares get the same value, and PA2 has its INVEN bit set, so PA2 is the
    exact complement of PA1.  Duty ~50% = full swing = loud.  Duty near 0% (or
    100%) = nearly DC across the speaker = quiet.
    Between sounds both pins are inputs with pull-ups (0 V across speaker, no drain).

  Behaviour recovered from the firmware
    * EEPROM[0] = starting position in the 32-entry interval table. Written once,
                  on the very first boot, from the chip's unique serial number, so
                  every unit starts at a different place in the "random" sequence.
    * EEPROM[1] = selected sound (0..6).
    * First sound plays ~1 s after power-up; the 2nd comes after only
      (interval/20 + 300) s; after that the table is followed normally.
    * A button PRESS (falling edge) advances to the next sound, saves it, and
      plays it after 100 ms.  Sounds are cut short if the button is pressed again.
    * Hold 5 s  -> 5 beeps, intervals /10, table restarts at entry 0.
      Hold 10 s -> 10 beeps, intervals x50, table restarts at entry 0.
      Neither is saved: a power cycle returns to normal timing.
*/

#include <Arduino.h>
#include <EEPROM.h>
#include <avr/sleep.h>
#include <avr/interrupt.h>
#include <util/delay.h>

// ------------------------------------------------------------------
//  Bring-up / debug switches
// ------------------------------------------------------------------
// BOOT_CHIRP : play a loud 3.75 kHz chirp (~0.75 s) as soon as power is applied.
//              If you hear NOTHING at power-up, the problem is the speaker/PWM
//              path.  If you hear it, PWM is fine and the issue is timing/sleep.
#define BOOT_CHIRP 1

// USE_SLEEP  : 1 = power-down sleep + RTC 1 s tick (final behaviour)
//              0 = never sleep, tick from busy-wait time (use to rule out RTC/sleep)
#define USE_SLEEP 1

// ------------------------------------------------------------------
//  Tunables
// ------------------------------------------------------------------

// The original multiplies the interval by 50 in 16-bit signed math, so in slow
// mode most intervals overflow (e.g. 917*50 wraps negative => plays every second).
// 0 = correct 32-bit maths (what you asked for), 1 = reproduce the original bug.
#define ORIGINAL_SLOW_MODE_BUG 0

// Intervals in seconds (identical to the table found in the firmware at 0x0911)
const uint16_t INTERVALS[32] = {
  300, 1463,  525,  917,  736,  554, 1481,  701,
 1475, 1186, 1307, 1633,  816,  530, 2215, 2634,
  714, 1291, 1650, 1416,  689, 1455, 2073, 2270,
 1491,  330, 2466, 2618, 2116,  745,  542, 2430
};

// ---- Sound definitions (table driven: add your own here) ----------
//   TONE    : 'count' beeps of 'freq' Hz, each 'onMs' long, 'gapMs' of silence
//             between beeps.  duty 0..255: ~127 = loudest, near 0 = quietest.
//   FADE    : 'freq' Hz fades in (duty 0 -> 'duty'), holds, fades out.
//   CRICKET : 4 kHz chirp. 'count' = pulses per chirp, 'repeat' = chirps,
//             'duty' = peak duty of each pulse.  (onMs / gapMs unused)
enum SoundType : uint8_t { SND_TONE, SND_FADE, SND_CRICKET };
struct Sound {
  SoundType type;
  uint16_t  freq;      // Hz
  uint8_t   duty;      // 0..255
  uint8_t   count;     // beeps (TONE) / pulses per chirp (CRICKET)
  uint16_t  onMs;      // beep length (TONE)
  uint16_t  gapMs;     // silence between beeps (TONE)
  uint8_t   repeat;    // chirps (CRICKET)
};

const Sound SOUNDS[] = {
//  type         freq  duty count  onMs gapMs repeat
  { SND_TONE,    3750, 123,  1,    750,    0,  1 },   // 1: loud 3.75 kHz
  { SND_TONE,    3750,   2,  1,    750,    0,  1 },   // 2: same, ~99% duty = quiet
  { SND_TONE,    6000, 123,  1,    750,    0,  1 },   // 3: 6 kHz
  { SND_FADE,   10000, 123,  1,      0,    0,  1 },   // 4: 10 kHz fade in/out
  { SND_FADE,   13500, 123,  1,      0,    0,  1 },   // 5: 13.5 kHz fade in/out
  { SND_CRICKET, 4000, 123,  3,      0,    0,  1 },   // 6: cricket, 1 chirp  x 3 pulses
  { SND_CRICKET, 4000, 123,  5,      0,    0,  2 },   // 7: cricket, 2 chirps x 5 pulses
  { SND_TONE,     810, 123,  3,    333,  666,  1 },   // 8: PC BIOS error: 3 x 810 Hz
};
const uint8_t NUM_SOUNDS = sizeof(SOUNDS) / sizeof(SOUNDS[0]);

// Timings taken from the firmware (ms)
const uint16_t FADE_STEP_MS   = 10;    // really 8 ms: delay is ms/4 truncated, x4
const uint16_t FADE_HOLD_MS   = 1250;
const uint16_t PRE_SOUND_MS   = 100;   // pause between trigger and sound
const uint8_t  CRICKET_STEP   = 3;     // duty increment per step
const uint8_t  CRICKET_GAP_MS = 5;     // silence after each pulse
const uint8_t  CRICKET_END_MS = 100;   // silence after each chirp
const uint8_t  BEEP_DUTY      = 15;    // quiet-ish beep
const uint16_t BEEP_FREQ      = 3750;

// Time per cricket duty step in microseconds.  Measured on the original: a
// 41-step ramp takes ~13.7 ms => 334 us/step.  Raise it to slow the chirp down,
// lower it to speed it up.
#define CRICKET_STEP_US 334

// ------------------------------------------------------------------
//  State
// ------------------------------------------------------------------
enum TimeMode : uint8_t { TM_NORMAL, TM_FAST, TM_SLOW };

volatile bool     btnWake    = false;   // set by ISR on ANY button edge
volatile bool     btnArmed   = true;    // set when button seen released
volatile uint16_t ticks      = 0;       // 1 Hz ticks from the RTC
static uint32_t   msClock    = 0;       // ms spent in our busy-wait delays
static uint32_t   pressStart = 0;       // msClock at accepted press

static uint8_t  soundIdx = 0;
static uint8_t  seqIdx   = 0;           // position in INTERVALS
static uint32_t elapsed  = 0;           // seconds since last sound
static uint8_t  stage    = 0;           // 0 = nothing played yet, 1 = one played, 2 = normal
static TimeMode timeMode = TM_NORMAL;
static uint16_t curPeriod = 0xFFFF;

// ------------------------------------------------------------------
//  Interrupts
// ------------------------------------------------------------------
ISR(RTC_PIT_vect) {
  RTC.PITINTFLAGS = RTC_PI_bm;
  ticks++;
}

void buttonISR() {                      // attachInterrupt(..., CHANGE)
  if (PORTA.IN & PIN6_bm) btnArmed = true;   // released
  btnWake = true;                            // main loop debounces & decides
}

static inline bool buttonDown() { return !(PORTA.IN & PIN6_bm); }

// ------------------------------------------------------------------
//  Speaker / PWM
// ------------------------------------------------------------------
static void spkOn() {                   // both pins to outputs, no pull-ups
  PORTA.PIN1CTRL = 0;
  PORTA.PIN2CTRL = PORT_INVEN_bm;
  PORTA.DIRSET   = PIN1_bm | PIN2_bm;
}

static void setFreq(uint32_t hz) {      // same prescaler search as the firmware
  uint32_t p = F_CPU / hz;
  uint8_t pre = 0;
  while (p >= 0x10001UL && pre < 7) {
    pre++;
    p >>= (pre < 5) ? 1 : 2;
  }
  curPeriod = (uint16_t)p;
  TCA0.SINGLE.CTRLA = (pre << 1) | TCA_SINGLE_ENABLE_bm;
  TCA0.SINGLE.PER   = curPeriod;
}

static inline void setCmp(uint16_t c) {
  TCA0.SINGLE.CMP2 = c;
  TCA0.SINGLE.CMP1 = c;
}

static void setDuty(uint8_t d) {        // duty 0..255 -> compare = PER * d / 255
  setCmp(((uint32_t)curPeriod * d) / 255UL);
}

static void spkOff() {                  // silence: both inputs with pull-ups
  setDuty(0);
  PORTA.DIRCLR   = PIN1_bm | PIN2_bm;
  PORTA.PIN1CTRL = PORT_PULLUPEN_bm;
  PORTA.PIN2CTRL = PORT_PULLUPEN_bm | PORT_INVEN_bm;
  PORTA.OUTSET   = PIN1_bm | PIN2_bm;
}

// Busy-wait milliseconds (no timer needed). msClock tracks time spent here.
static void delayMs(uint16_t ms) {
  while (ms--) { _delay_ms(1); msClock++; }
}

// A new press while a sound is playing cuts it short (as in the original)
static inline bool abortReq() { return btnWake && btnArmed && buttonDown(); }

// Delay abandoned (in quarters) when the button is pressed - as original
static void delayInt(uint16_t ms) {
  uint16_t q = ms >> 2;
  for (uint8_t i = 0; i < 4; i++) {
    if (abortReq()) break;
    delayMs(q);
  }
}

// Called from loop(): returns true once per debounced press
static bool pollButton() {
  if (!btnWake) return false;
  delayMs(25);                          // let contacts settle
  btnWake = false;
  if (buttonDown()) {
    if (btnArmed) { btnArmed = false; return true; }
  } else {
    btnArmed = true;
  }
  return false;
}

// ------------------------------------------------------------------
//  Sounds
// ------------------------------------------------------------------
static void playTone(const Sound &s) {
  for (uint8_t i = 0; i < s.count; i++) {
    if (i && abortReq()) break;
    spkOn();
    setFreq(s.freq);
    setDuty(s.duty);
    delayInt(s.onMs);
    spkOff();
    if (i + 1 < s.count) delayInt(s.gapMs);
  }
}

static void playFade(const Sound &s) {
  spkOn();
  setFreq(s.freq);
  for (uint8_t i = 0; i < s.duty; i++) { setDuty(i); delayInt(FADE_STEP_MS); }
  setDuty(s.duty);
  delayInt(FADE_HOLD_MS);
  for (uint8_t i = s.duty; i > 0; i--) { setDuty(i); delayInt(FADE_STEP_MS); }
  spkOff();
}

// Each pulse ramps the duty 0 -> peak -> 0 in steps of 3 (41 up, 41 down).
// The compare value is stepped with fixed-point maths and every step lasts a
// fixed CRICKET_STEP_US, so timing no longer depends on compiler optimisation.
static void playCricket(const Sound &s) {
  spkOn();
  setFreq(s.freq);
  const uint8_t  n      = s.duty / CRICKET_STEP;
  const uint32_t stepFp = (((uint32_t)curPeriod * CRICKET_STEP) << 8) / 255UL;
  const uint32_t topFp  = (((uint32_t)curPeriod * n * CRICKET_STEP) << 8) / 255UL;

  for (uint8_t c = 0; c < s.repeat; c++) {
    for (uint8_t p = 0; p < s.count; p++) {
      uint32_t acc = 0;
      for (uint8_t k = 0; k < n; k++) {            // fade in:  duty 0 .. peak-3
        setCmp(acc >> 8);
        acc += stepFp;
        _delay_us(CRICKET_STEP_US - 10);
      }
      acc = topFp;
      for (uint8_t k = 0; k < n; k++) {            // fade out: duty peak .. 3
        setCmp(acc >> 8);
        acc -= stepFp;
        _delay_us(CRICKET_STEP_US - 10);
      }
      if (!abortReq()) delayMs(CRICKET_GAP_MS);
    }
    if (!abortReq()) delayMs(CRICKET_END_MS);
  }
  spkOff();
}

static void playSound(uint8_t i) {
  delayMs(PRE_SOUND_MS);
  const Sound &s = SOUNDS[i];
  switch (s.type) {
    case SND_TONE:    playTone(s);    break;
    case SND_FADE:    playFade(s);    break;
    case SND_CRICKET: playCricket(s); break;
  }
}

static void beeps(uint8_t n) {
  for (uint8_t i = 0; i < n; i++) {
    spkOn();
    setFreq(BEEP_FREQ);
    setDuty(BEEP_DUTY);
    delayInt(200);
    spkOff();
    delayMs(200);
  }
}

// ------------------------------------------------------------------
//  Timing logic
// ------------------------------------------------------------------
static bool intervalDue() {
  uint32_t iv = INTERVALS[seqIdx];
  switch (timeMode) {
    case TM_FAST:
      return elapsed >= iv / 10;
    case TM_SLOW:
#if ORIGINAL_SLOW_MODE_BUG
      return (int32_t)elapsed >= (int32_t)(int16_t)(uint16_t)(iv * 50);
#else
      return elapsed >= iv * 50UL;
#endif
    default:
      if (elapsed >= iv) return true;
      return (stage == 1) && (elapsed >= iv / 20 + 300);   // shortened 2nd interval
  }
}

static void processTicks(uint16_t n) {
  bool due = (stage == 0) || intervalDue();    // first tick after power-up plays at once
  if (due) {
    playSound(soundIdx);
    seqIdx  = (seqIdx + 1) & 31;
    elapsed = 0;
    if (stage < 2) stage++;
  } else {
    elapsed += n;
  }
}

static void setTimeMode(TimeMode m, uint8_t nBeeps) {
  timeMode = m;
  seqIdx   = 0;
  elapsed  = 0;
  beeps(nBeeps);
}

static void handleHold() {
  bool did5 = false, did10 = false;
  while (buttonDown()) {
    uint32_t held = msClock - pressStart;
    if (!did5  && held >= 5000)  { did5  = true; setTimeMode(TM_FAST, 5);  }
    if (!did10 && held >= 10000) { did10 = true; setTimeMode(TM_SLOW, 10); }
    delayMs(10);
  }
  delayMs(25);                          // release settle
  btnWake  = false;
  btnArmed = true;
}

// ------------------------------------------------------------------
//  Setup / loop
// ------------------------------------------------------------------
void setup() {
  // Everything idle with pull-ups (same as the original, incl. PA0)
  PORTA.PIN0CTRL = PORT_PULLUPEN_bm;
  PORTA.PIN1CTRL = PORT_PULLUPEN_bm;
  PORTA.PIN2CTRL = PORT_PULLUPEN_bm | PORT_INVEN_bm;
  PORTA.PIN3CTRL = PORT_PULLUPEN_bm;
  PORTA.PIN6CTRL = PORT_PULLUPEN_bm;
  PORTA.PIN7CTRL = PORT_PULLUPEN_bm;

  // Take TCA0 out of the core's split mode into 16-bit single-slope PWM
  PORTMUX.CTRLC = 0x01;                    // present in the original init; harmless
  TCA0.SINGLE.CTRLA = 0;
  TCA0.SINGLE.CTRLESET = TCA_SINGLE_CMD_RESET_gc;
  TCA0.SINGLE.CTRLD = 0;
  TCA0.SINGLE.CTRLB = TCA_SINGLE_CMP1EN_bm | TCA_SINGLE_CMP2EN_bm |
                      TCA_SINGLE_WGMODE_SINGLESLOPE_gc;
  TCA0.SINGLE.PER  = 0xFFFF;
  TCA0.SINGLE.CMP1 = 0;
  TCA0.SINGLE.CMP2 = 0;
  TCA0.SINGLE.CTRLA = TCA_SINGLE_ENABLE_bm;

  // EEPROM: [0] = sequence start (random per chip, once), [1] = sound
  uint8_t b = EEPROM.read(0);
  if (b == 0xFF) {
    seqIdx = (uint8_t)(SIGROW.SERNUM6 + SIGROW.SERNUM7 +
                       SIGROW.SERNUM8 + SIGROW.SERNUM9) & 0x1F;
    EEPROM.update(0, seqIdx);
    EEPROM.update(1, 0);
  } else {
    seqIdx = b & 0x1F;
  }
  soundIdx = EEPROM.read(1) % NUM_SOUNDS;

#if USE_SLEEP
  // RTC periodic interrupt, 1 s, from the internal 32 kHz oscillator
  while (RTC.STATUS) {}
  RTC.CLKSEL     = RTC_CLKSEL_INT32K_gc;
  RTC.PITINTCTRL = RTC_PI_bm;
  RTC.PITCTRLA   = RTC_PERIOD_CYC32768_gc | RTC_PITEN_bm;

  set_sleep_mode(SLEEP_MODE_PWR_DOWN);
#endif

  attachInterrupt(digitalPinToInterrupt(PIN_PA6), buttonISR, CHANGE);

#if BOOT_CHIRP
  playTone({ SND_TONE, 3750, 123, 1, 750, 0, 1 });   // proves the speaker/PWM path
  delayMs(300);
#endif
}

void loop() {
  if (pollButton()) {                      // button press: next sound
    pressStart = msClock;
    soundIdx = (soundIdx + 1) % NUM_SOUNDS;
    EEPROM.update(1, soundIdx);
    playSound(soundIdx);
    return;
  }

  if (buttonDown()) {                      // still held: 5 s / 10 s modes
    handleHold();
    return;
  }

#if !USE_SLEEP
  static uint32_t lastTick = 0;
  delayMs(1);
  if (msClock - lastTick >= 1000) { lastTick += 1000; ticks++; }
#endif

  uint16_t n;
  noInterrupts();
  n = ticks;
  ticks = 0;
  interrupts();
  if (n) {
    processTicks(n);
    return;
  }

#if USE_SLEEP
  // Nothing to do: power-down until the next RTC tick or button edge
  cli();
  if (!btnWake && !ticks) {
    sleep_enable();
    sei();
    sleep_cpu();
    sleep_disable();
  } else {
    sei();
  }
#endif
}
