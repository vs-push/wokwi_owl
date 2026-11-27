#include <Servo.h>

// Feature switches (1=enabled, 0=disabled)
#define ENABLE_PIR 1
#define ENABLE_LIGHT 1
#define ENABLE_POT 1

// Pins
// Eyes: two common-cathode RGB LEDs (PWM pins)
const uint8_t L_EYE_R = 2, L_EYE_G = 3, L_EYE_B = 4;
const uint8_t R_EYE_R = 5, R_EYE_G = 6, R_EYE_B = 7;
// Chest: smart-textile RGB LED (PWM pins)
const uint8_t CHEST_R = 8, CHEST_G = 9, CHEST_B = 10;
// Wings: two servo motors
const uint8_t PIN_WING_L = 22, PIN_WING_R = 23;
// Buttons (INPUT_PULLUP, pressed = LOW)
const uint8_t BTN_CROWDED = 30; // red button
const uint8_t BTN_SPACE = 31;   // green button
const uint8_t BTN_FRIEND = 32;  // blue button
const uint8_t BTN_CLAW = 33;    // claw / "nail" button
// Extra sensors
const uint8_t PIN_PIR = 40;
const uint8_t PIN_LIGHT = A0; // photoresistor module AO
const uint8_t PIN_POT = A1;

// Wing angles
// Angles are for the LEFT wing; the right wing is mirrored (180 - angle).
const int WING_CLOSED = 20; // wings folded against the body
const int WING_OPEN = 110;  // wings spread
const int FLAP_LOW = 40;    // flapping range
const int FLAP_HIGH = 130;
const unsigned long WING_STEP_MS = 8; // smooth move speed (1 deg / 8 ms)
const unsigned long FLAP_STEP_MS = 4; // flapping speed   (1 deg / 4 ms)

// Moods
const unsigned long MOOD_MIN_MS = 60000UL;      // 1 min
const unsigned long MOOD_MAX_MS = 180000UL;     // 3 min
const unsigned long MOOD_DEFAULT_MS = 120000UL; // 2 min (used if no pot)

// Type
enum OwlState
{
  CROWDED,
  SPACE,
  FRIEND,
  FRIEND_CALM
};
const char *STATE_NAME[] = {"CROWDED",
                            "SPACE",
                            "FRIEND (flapping)",
                            "FRIEND (calm)"};

struct RGB
{
  uint8_t r, g, b;
};
const RGB RED = {255, 0, 0};
const RGB GREEN = {0, 255, 0};
const RGB BLUE = {0, 0, 255};
const RGB OFF = {0, 0, 0};

struct Button
{
  uint8_t pin;
  bool stable; // debounced level
  bool lastRead;
  unsigned long changedAt;
};

// Global
Servo wingL, wingR;
OwlState state = SPACE;
RGB eyeColor = GREEN;

int wingPos = WING_CLOSED; // current left-wing angle
int wingTarget = WING_OPEN;
int flapDir = +1;
unsigned long lastWingStep = 0;

float brightness = 1.0; // 0.1 .. 1.0 (from light sensor)
unsigned long moodPeriod = MOOD_DEFAULT_MS;
unsigned long moodStart = 0;
unsigned long lastMoodLog = 0;

// Eye blink (used by PIR "owl notices someone")
uint8_t blinkSteps = 0;
unsigned long lastBlink = 0;
bool pirLast = LOW;

Button buttons[] = {
    {BTN_CROWDED, HIGH, HIGH, 0},
    {BTN_SPACE, HIGH, HIGH, 0},
    {BTN_FRIEND, HIGH, HIGH, 0},
    {BTN_CLAW, HIGH, HIGH, 0},
};
const uint8_t NUM_BUTTONS = sizeof(buttons) / sizeof(buttons[0]);

// Helper part
void writeRGB(uint8_t pr, uint8_t pg, uint8_t pb, RGB c)
{
  analogWrite(pr, (uint8_t)(c.r * brightness));
  analogWrite(pg, (uint8_t)(c.g * brightness));
  analogWrite(pb, (uint8_t)(c.b * brightness));
}

void showEyes(RGB c)
{
  writeRGB(L_EYE_R, L_EYE_G, L_EYE_B, c);
  writeRGB(R_EYE_R, R_EYE_G, R_EYE_B, c);
}

void writeWings(int angle)
{
  wingL.write(angle);
  wingR.write(180 - angle); // mirrored servo
}

// Hue 0..360 -> RGB (full saturation, full value)
RGB hsvToRgb(float h)
{
  float x = 1.0 - fabs(fmod(h / 60.0, 2.0) - 1.0);
  float r = 0, g = 0, b = 0;
  if (h < 60)
  {
    r = 1;
    g = x;
  }
  else if (h < 120)
  {
    r = x;
    g = 1;
  }
  else if (h < 180)
  {
    g = 1;
    b = x;
  }
  else if (h < 240)
  {
    g = x;
    b = 1;
  }
  else if (h < 300)
  {
    r = x;
    b = 1;
  }
  else
  {
    r = 1;
    b = x;
  }
  RGB c = {(uint8_t)(r * 255), (uint8_t)(g * 255), (uint8_t)(b * 255)};
  return c;
}

// Machine state
void setState(OwlState s)
{
  state = s;
  switch (s)
  {
  case CROWDED:
    eyeColor = RED;
    wingTarget = WING_CLOSED;
    break;
  case SPACE:
    eyeColor = GREEN;
    wingTarget = WING_OPEN;
    break;
  case FRIEND:
    eyeColor = BLUE;
    flapDir = +1;
    break;
  case FRIEND_CALM:
    eyeColor = BLUE;
    wingTarget = WING_OPEN;
    break;
  }
  blinkSteps = 0;
  showEyes(eyeColor);
  Serial.print(F("[OWL] State -> "));
  Serial.println(STATE_NAME[s]);
}

void onButton(uint8_t pin)
{
  switch (pin)
  {
  case BTN_CROWDED:
    setState(CROWDED);
    break;
  case BTN_SPACE:
    setState(SPACE);
    break;
  case BTN_FRIEND:
    setState(FRIEND);
    break;
  case BTN_CLAW:
    if (state == FRIEND)
    {
      Serial.println(F("[OWL] Claw tickled - stop flapping"));
      setState(FRIEND_CALM);
    }
    else
    {
      Serial.println(F("[OWL] Claw pressed (no effect in this state)"));
    }
    break;
  }
}

// input
void readButtons(unsigned long now)
{
  for (uint8_t i = 0; i < NUM_BUTTONS; i++)
  {
    Button &b = buttons[i];
    bool r = digitalRead(b.pin);
    if (r != b.lastRead)
    {
      b.lastRead = r;
      b.changedAt = now;
    }
    if (now - b.changedAt > 30 && r != b.stable)
    { // 30 ms debounce
      b.stable = r;
      if (r == LOW)
        onButton(b.pin); // falling edge = press
    }
  }
}

// Serial commands - the same idea as the original owl, which was provided in the lecture
// its state from a Raspberry Pi over serial. c=crowded s=space f=friend t=tickle
void readSerial()
{
  while (Serial.available())
  {
    char c = tolower(Serial.read());
    if (c == 'c')
      onButton(BTN_CROWDED);
    else if (c == 's')
      onButton(BTN_SPACE);
    else if (c == 'f')
      onButton(BTN_FRIEND);
    else if (c == 't')
      onButton(BTN_CLAW);
  }
}

void readExtraSensors(unsigned long now)
{
#if ENABLE_LIGHT
  // Photoresistor module: brighter light -> lower analog value.
  // Dark room -> dim the owl (min 15 %) so it is not glaring.
  int raw = analogRead(PIN_LIGHT);
  float target = constrain(map(raw, 1000, 300, 15, 100), 15, 100) / 100.0;
  brightness += (target - brightness) * 0.05; // smooth
#endif

#if ENABLE_POT
  moodPeriod = map(analogRead(PIN_POT), 0, 1023, MOOD_MIN_MS / 1000, MOOD_MAX_MS / 1000) * 1000UL;
#endif

#if ENABLE_PIR
  bool pir = digitalRead(PIN_PIR);
  if (pir == HIGH && pirLast == LOW)
  {
    Serial.println(F("[PIR] Motion - owl notices someone (blink)"));
    blinkSteps = 4; // off-on-off-on
    lastBlink = now;
  }
  pirLast = pir;
#endif
}

// attempted outputs
void updateWings(unsigned long now)
{
  if (state == FRIEND)
  {
    if (now - lastWingStep < FLAP_STEP_MS)
      return;
    lastWingStep = now;
    if (wingPos < FLAP_LOW)
      wingPos++; // first get into range
    else if (wingPos > FLAP_HIGH)
      wingPos--;
    else
    {
      wingPos += flapDir;
      if (wingPos >= FLAP_HIGH)
        flapDir = -1;
      if (wingPos <= FLAP_LOW)
        flapDir = +1;
    }
    writeWings(wingPos);
  }
  else
  {
    if (wingPos == wingTarget || now - lastWingStep < WING_STEP_MS)
      return;
    lastWingStep = now;
    wingPos += (wingTarget > wingPos) ? 1 : -1; // wanna see it glide? this does it smoothlyyy
    writeWings(wingPos);
  }
}

void updateEyes(unsigned long now)
{
  if (blinkSteps > 0)
  {
    if (now - lastBlink >= 150)
    {
      lastBlink = now;
      blinkSteps--;
    }
    showEyes((blinkSteps % 2 == 1) ? OFF : eyeColor);
  }
  else
  {
    showEyes(eyeColor); // refresh (brightness change attempt)
  }
}

void updateMood(unsigned long now)
{
  float phase = (float)((now - moodStart) % moodPeriod) / moodPeriod; // 0..1
  float hue = phase * 360.0;
  writeRGB(CHEST_R, CHEST_G, CHEST_B, hsvToRgb(hue));

  if (now - lastMoodLog >= 10000)
  { // log every 10 s
    lastMoodLog = now;
    Serial.print(F("[MOOD] hue="));
    Serial.print((int)hue);
    Serial.print(F(" deg, cycle="));
    Serial.print(moodPeriod / 1000);
    Serial.print(F(" s, brightness="));
    Serial.print((int)(brightness * 100));
    Serial.println(F(" %"));
  }
}

// setup here
void setup()
{
  Serial.begin(115200);

  const uint8_t ledPins[] = {L_EYE_R, L_EYE_G, L_EYE_B, R_EYE_R, R_EYE_G, R_EYE_B,
                             CHEST_R, CHEST_G, CHEST_B};
  for (uint8_t p : ledPins)
    pinMode(p, OUTPUT);
  for (uint8_t i = 0; i < NUM_BUTTONS; i++)
    pinMode(buttons[i].pin, INPUT_PULLUP);
  pinMode(PIN_PIR, INPUT);

  wingL.attach(PIN_WING_L);
  wingR.attach(PIN_WING_R);
  writeWings(wingPos);

  Serial.println(F("=== IoT Owl ready ==="));
  Serial.println(F("Buttons: RED=crowded, GREEN=space, BLUE=friend, CLAW=stop flapping"));
  Serial.println(F("Serial : c / s / f / t"));

  moodStart = millis();
  setState(SPACE);
}

void loop()
{
  unsigned long now = millis();
  readButtons(now);
  readSerial();
  readExtraSensors(now);
  updateWings(now);
  updateEyes(now);
  updateMood(now);
}
