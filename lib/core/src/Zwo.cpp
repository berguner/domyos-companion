#include "Zwo.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

namespace Plan {

namespace {

constexpr int kMaxAttrs = 16;

struct Attr {
  const char* name;
  size_t nameLen;
  const char* value;
  size_t valueLen;
};

struct Tag {
  const char* name = nullptr;
  size_t nameLen = 0;
  Attr attrs[kMaxAttrs];
  int count = 0;
  bool closing = false;      // </name>
  bool selfClosing = false;  // <name ... />
  const char* end = nullptr; // just past '>'
};

bool ieq(const char* a, size_t n, const char* b) {
  const size_t m = strlen(b);
  if (n != m) return false;
  for (size_t i = 0; i < n; i++) {
    if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
  }
  return true;
}

bool isNameChar(char c) { return isalnum((unsigned char)c) || c == '_' || c == '-' || c == ':' || c == '.'; }

// Parses the tag starting at `p` (which points at '<'). Comments, <?...?> and
// <!...> come back with an empty name.
bool nextTag(const char* p, Tag& t) {
  t = Tag();
  if (*p != '<') return false;
  p++;
  if (*p == '!' || *p == '?') {
    const char* e = (strncmp(p, "!--", 3) == 0) ? strstr(p, "-->") : strchr(p, '>');
    if (e == nullptr) return false;
    t.end = e + (*e == '-' ? 3 : 1);
    return true;
  }
  if (*p == '/') {
    t.closing = true;
    p++;
  }
  t.name = p;
  while (isNameChar(*p)) p++;
  t.nameLen = (size_t)(p - t.name);
  for (;;) {
    while (isspace((unsigned char)*p)) p++;
    if (*p == 0) return false;
    if (*p == '>') {
      t.end = p + 1;
      return true;
    }
    if (*p == '/' && p[1] == '>') {
      t.selfClosing = true;
      t.end = p + 2;
      return true;
    }
    Attr a;
    a.name = p;
    while (isNameChar(*p)) p++;
    a.nameLen = (size_t)(p - a.name);
    if (a.nameLen == 0) return false;
    while (isspace((unsigned char)*p)) p++;
    if (*p != '=') continue;  // attribute without a value
    p++;
    while (isspace((unsigned char)*p)) p++;
    const char q = *p;
    if (q != '"' && q != '\'') return false;
    a.value = ++p;
    while (*p && *p != q) p++;
    if (*p == 0) return false;
    a.valueLen = (size_t)(p - a.value);
    p++;
    if (t.count < kMaxAttrs) t.attrs[t.count++] = a;
  }
}

bool attr(const Tag& t, const char* name, float& out) {
  for (int i = 0; i < t.count; i++) {
    if (!ieq(t.attrs[i].name, t.attrs[i].nameLen, name)) continue;
    char buf[24];
    const size_t n = t.attrs[i].valueLen < sizeof(buf) - 1 ? t.attrs[i].valueLen : sizeof(buf) - 1;
    memcpy(buf, t.attrs[i].value, n);
    buf[n] = 0;
    char* end = nullptr;
    const float v = strtof(buf, &end);
    if (end == buf) return false;
    out = v;
    return true;
  }
  return false;
}

// Element text up to the next '<', with the five XML entities decoded.
void text(const char* p, char* out, size_t outLen) {
  size_t n = 0;
  while (*p && *p != '<' && n + 1 < outLen) {
    if (*p == '&') {
      static const struct {
        const char* ent;
        char c;
      } kEnt[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
      bool done = false;
      for (const auto& e : kEnt) {
        const size_t l = strlen(e.ent);
        if (strncmp(p, e.ent, l) == 0) {
          out[n++] = e.c;
          p += l;
          done = true;
          break;
        }
      }
      if (done) continue;
    }
    out[n++] = *p++;
  }
  out[n] = 0;
  // trim
  while (n > 0 && isspace((unsigned char)out[n - 1])) out[--n] = 0;
  size_t s = 0;
  while (out[s] && isspace((unsigned char)out[s])) s++;
  if (s) memmove(out, out + s, n - s + 1);
}

struct Ctx {
  Workout* w;
  bool distance = false;  // durationType distance: Duration is metres
  const ZwoPaces* paces;
  bool needsPace = false;
  unsigned used = 0;      // bit per pace index used
};

int effectiveIndex(int paceIndex, const ZwoPaces& paces) {
  if (paceIndex >= 0 && paceIndex < kZwoPaces) return paceIndex;
  const int d = paces.defaultIndex;
  return (d >= 0 && d < kZwoPaces) ? d : 3;
}

// km/h for a fraction of the reference speed; 0 if no reference.
float kmhFor(Ctx& c, float power, int paceIndex) {
  const int i = effectiveIndex(paceIndex, *c.paces);
  c.used |= 1u << i;
  const float ref = zwoReferencePace(i, *c.paces);
  if (ref <= 0) {
    c.needsPace = true;
    return 0;
  }
  return roundKmh(power * 3600.0f / ref);
}

// Incline attribute: a fraction up to 0.40, else already in % (QZ's rule).
float inclineOf(const Tag& t) {
  float v;
  if (!attr(t, "Incline", v)) return -1;
  if (fabsf(v) <= 0.40f) v *= 100.0f;
  return v < 0 ? 0 : v;
}

void add(Ctx& c, float amount, float kmhStart, float kmhEnd, float incline) {
  Workout& w = *c.w;
  if (amount <= 0) return;
  if (w.count >= kMaxSteps) {
    w.truncated = true;
    return;
  }
  Step& s = w.steps[w.count++];
  s = Step();
  s.kind = c.distance ? Step::Kind::Distance : Step::Kind::Time;
  s.amount = amount;
  s.kmhStart = kmhStart;
  s.kmhEnd = kmhEnd;
  s.incline = incline;
  float avgMps = (kmhStart + kmhEnd) / 2 / 3.6f;
  if (avgMps <= 0) {  // no target: a guess for the chart
    const float ref = zwoReferencePace(-1, *c.paces);
    if (ref > 0) avgMps = 0.7f * 1000.0f / ref;
  }
  if (c.distance) {
    s.estMetres = amount;
    s.estSeconds = avgMps > 0 ? amount / avgMps : 0;
  } else {
    s.estSeconds = amount;
    s.estMetres = amount * avgMps;
  }
  w.totalSeconds += s.estSeconds;
  w.totalMetres += s.estMetres;
}

// -1 when there is no `pace`: the default.
int paceIndexOf(const Tag& t) {
  float v;
  return attr(t, "pace", v) ? (int)v : -1;
}

void element(Ctx& c, const Tag& t) {
  const int pace = paceIndexOf(t);
  const float incline = inclineOf(t);
  float d = 0, a = 0, b = 0;
  if (ieq(t.name, t.nameLen, "SteadyState")) {
    attr(t, "Duration", d);
    float kmh = 0;
    if (attr(t, "Speed", a) && a > 0) {
      kmh = roundKmh(a * 3.6f);  // m/s
    } else if (attr(t, "Power", a) || attr(t, "PowerLow", a)) {
      kmh = kmhFor(c, a, pace);
    }
    add(c, d, kmh, kmh, incline);
  } else if (ieq(t.name, t.nameLen, "Ramp") || ieq(t.name, t.nameLen, "Warmup") ||
             ieq(t.name, t.nameLen, "Cooldown")) {
    attr(t, "Duration", d);
    attr(t, "PowerLow", a);
    attr(t, "PowerHigh", b);
    add(c, d, kmhFor(c, a, pace), kmhFor(c, b, pace), incline);
  } else if (ieq(t.name, t.nameLen, "IntervalsT")) {
    float reps = 1, on = 0, off = 0, onP = 0, offP = 0;
    attr(t, "Repeat", reps);
    attr(t, "OnDuration", on);
    attr(t, "OffDuration", off);
    attr(t, "OnPower", onP);
    attr(t, "OffPower", offP);
    const float onKmh = kmhFor(c, onP, pace), offKmh = kmhFor(c, offP, pace);
    // A huge or broken Repeat must not spin: stop once the step list is full.
    const int n = (reps > 0 && reps < (float)kMaxSteps) ? (int)reps : (reps >= (float)kMaxSteps ? (int)kMaxSteps : 0);
    for (int i = 0; i < n && !c.w->truncated; i++) {
      add(c, on, onKmh, onKmh, incline);
      add(c, off, offKmh, offKmh, incline);
    }
  } else if (ieq(t.name, t.nameLen, "FreeRide") || ieq(t.name, t.nameLen, "MaxEffort")) {
    attr(t, "Duration", d);
    add(c, d, 0, 0, incline);
  }
}

}  // namespace

bool ZwoPaces::any() const {
  for (float p : secPerKm) {
    if (p > 0) return true;
  }
  return false;
}

const char* zwoPaceName(int paceIndex) {
  static const char* kNames[kZwoPaces] = {"mile", "5k", "10k", "HM", "M"};
  return (paceIndex >= 0 && paceIndex < kZwoPaces) ? kNames[paceIndex] : "?";
}

float zwoReferencePace(int paceIndex, const ZwoPaces& paces) {
  static const float kMetres[kZwoPaces] = {1609.344f, 5000.0f, 10000.0f, 21097.5f, 42195.0f};
  const int i = effectiveIndex(paceIndex, paces);
  if (paces.secPerKm[i] > 0) return paces.secPerKm[i];
  // The nearest set reference (by distance ratio); ties go to the shorter one.
  int from = -1;
  float best = 0;
  for (int j = 0; j < kZwoPaces; j++) {
    if (paces.secPerKm[j] <= 0) continue;
    const float gap = fabsf(logf(kMetres[i] / kMetres[j]));
    if (from < 0 || gap < best - 1e-6f) {
      from = j;
      best = gap;
    }
  }
  if (from < 0) return 0;
  // Riegel: t2 = t1 * (d2/d1)^1.06, so pace2 = pace1 * (d2/d1)^0.06.
  return paces.secPerKm[from] * powf(kMetres[i] / kMetres[from], 0.06f);
}

bool parseZwo(const char* xml, const char* fallbackName, const ZwoPaces& paces, Workout& out, const char** error,
              unsigned* usedPaces) {
  static const char* sink;
  if (error == nullptr) error = &sink;
  *error = nullptr;
  out.clear();
  strncpy(out.name, fallbackName ? fallbackName : "Workout", kNameLen - 1);
  out.name[kNameLen - 1] = 0;

  Ctx c;
  c.w = &out;
  c.paces = &paces;
  if (usedPaces) *usedPaces = 0;
  bool inWorkout = false, sawWorkout = false;
  char sport[16] = {0};

  const char* p = xml;
  Tag t;
  while ((p = strchr(p, '<')) != nullptr) {
    if (!nextTag(p, t)) {
      *error = "not a valid .zwo file";
      return false;
    }
    p = t.end;
    if (t.nameLen == 0) continue;
    if (t.closing) {
      if (ieq(t.name, t.nameLen, "workout")) inWorkout = false;
      continue;
    }
    if (inWorkout) {
      element(c, t);
    } else if (ieq(t.name, t.nameLen, "workout") && !t.selfClosing) {
      inWorkout = sawWorkout = true;
    } else if (!t.selfClosing && ieq(t.name, t.nameLen, "name")) {
      char name[kNameLen];
      text(p, name, sizeof(name));
      if (name[0]) strcpy(out.name, name);
    } else if (!t.selfClosing && ieq(t.name, t.nameLen, "sportType")) {
      text(p, sport, sizeof(sport));
    } else if (!t.selfClosing && ieq(t.name, t.nameLen, "durationType")) {
      char dt[16];
      text(p, dt, sizeof(dt));
      c.distance = ieq(dt, strlen(dt), "distance");
    }
  }

  bool run = false;
  for (size_t i = 0; sport[i]; i++) {
    if (strncasecmp(sport + i, "run", 3) == 0) run = true;
  }
  if (!sawWorkout) {
    *error = "not a .zwo workout";
    return false;
  }
  if (!run) {
    *error = sport[0] ? "not a running workout" : "no <sportType>run</sportType>";
    return false;
  }
  if (usedPaces) *usedPaces = c.used;
  if (c.needsPace) {
    *error = "needs a race pace in the profile";
    out.count = 0;
    return false;
  }
  if (out.count == 0) {
    *error = "no steps";
    return false;
  }
  return true;
}

}  // namespace Plan
