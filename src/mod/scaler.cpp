#include "scaler.h"
#include <emmintrin.h>

typedef void* Handle;
extern "C" {
__declspec(dllimport) Handle __stdcall LoadLibraryA(const char*);
__declspec(dllimport) void* __stdcall GetProcAddress(Handle, const char*);
long _InterlockedExchangeAdd(long volatile*, long);
long _InterlockedExchange(long volatile*, long);
}
#pragma intrinsic(_InterlockedExchangeAdd, _InterlockedExchange)

namespace {
const int MAX_SIZE = 8192, MAX_THREADS = scaler::MOST_PARTS, TAPS = 4, MARGIN = 8;
const int ONE = 1 << 14;            // weights are in 1/16384

struct SystemInfo { unsigned long unused[5]; unsigned long processors; unsigned long rest[3]; };
Handle(__stdcall* createSemaphore)(void*, long, long, const char*);
int(__stdcall* releaseSemaphore)(Handle, long, long*);
unsigned long(__stdcall* waitFor)(Handle, unsigned long);

Handle begin, done;
int threads;                        // besides the calling one
void (*volatile job)(void*, int, int);
void* volatile jobData;
volatile long nextPart;

void takeParts()
{
    for (int part; (part = _InterlockedExchangeAdd(&nextPart, 1)) <= threads;)
        job(jobData, part, threads + 1);
}

unsigned long __stdcall worker(void*)
{
    for (;;) {
        waitFor(begin, 0xffffffff);
        takeParts();
        releaseSemaphore(done, 1, 0);
    }
}

struct Lines {                      // one per thread: the source rows in use, already as wide as the target
    __m128i pixels[TAPS][MAX_SIZE / 2 + 1];
    int row[TAPS];
    __m128i source[(MAX_SIZE + 2 * MARGIN) / 2];
};
Lines* lines;

void start()
{
    Handle kernel = LoadLibraryA("kernel32.dll");
    createSemaphore = (Handle(__stdcall*)(void*, long, long, const char*))GetProcAddress(kernel, "CreateSemaphoreA");
    releaseSemaphore = (int(__stdcall*)(Handle, long, long*))GetProcAddress(kernel, "ReleaseSemaphore");
    waitFor = (unsigned long(__stdcall*)(Handle, unsigned long))GetProcAddress(kernel, "WaitForSingleObject");
    typedef Handle(__stdcall * CreateThread)(void*, unsigned long, unsigned long(__stdcall*)(void*), void*, unsigned long, unsigned long*);
    CreateThread createThread = (CreateThread)GetProcAddress(kernel, "CreateThread");
    SystemInfo info;
    ((void(__stdcall*)(SystemInfo*))GetProcAddress(kernel, "GetSystemInfo"))(&info);
    typedef void*(__stdcall * Allocate)(void*, unsigned long, unsigned long, unsigned long);
    lines = (Lines*)((Allocate)GetProcAddress(kernel, "VirtualAlloc"))(0, sizeof(Lines) * MAX_THREADS, 0x3000, 4);
    begin = createSemaphore(0, 0, MAX_THREADS, 0);
    done = createSemaphore(0, 0, MAX_THREADS, 0);
    int wanted = int(info.processors) - 1;
    if (wanted > MAX_THREADS - 1)
        wanted = MAX_THREADS - 1;
    for (int i = 0; i < wanted; ++i)
        if (createThread(0, 0, worker, 0, 0, 0))
            ++threads;
}

int floorOf(double v)
{
    int i = int(v);
    return i > v ? i - 1 : i;
}

double absolute(double v) { return v < 0 ? -v : v; }

// How much a source pixel at this distance counts: a cubic curve (Catmull-Rom) to enlarge, a tent over all pixels covered to reduce.
double weight(double distance, double step)
{
    double d = absolute(distance);
    if (step > 1)
        return d < step ? 1 - d / step : 0;
    if (d < 1)
        return (1.5 * d - 2.5) * d * d + 1;
    return d < 2 ? ((-0.5 * d + 2.5) * d - 4) * d + 2 : 0;
}

struct Tap { int first; short weights[TAPS]; };

void findTaps(Tap* taps, int from, int to, double start, double step)
{
    if (step > 2)
        step = 2;                                       // four pixels reach no farther
    for (int i = from; i < to; ++i) {
        double centre = start + (i + 0.5) * step - 0.5, w[TAPS], sum = 0;
        Tap& t = taps[i];
        t.first = floorOf(centre) - 1;
        for (int k = 0; k < TAPS; ++k)
            sum += w[k] = weight(t.first + k - centre, step);
        int left = ONE;
        for (int k = 0; k < TAPS; ++k)
            left -= t.weights[k] = short(floorOf(w[k] / sum * ONE + 0.5));
        t.weights[1] = short(t.weights[1] + left);
    }
}

Tap columns[MAX_SIZE], rows[MAX_SIZE];

struct Job {
    const scaler::Picture* source;
    const scaler::Target* target;
    scaler::Area area;
};

int within(int v, int limit) { return v < 0 ? 0 : v >= limit ? limit - 1 : v; }

// A source row as four 16-bit numbers a pixel, 0 to 255 each, stretched to the target's columns in 1/8 steps.
const __m128i* line(Lines& mine, const Job& j, int y)
{
    int slot = y & (TAPS - 1);
    __m128i* out = mine.pixels[slot];
    if (mine.row[slot] == y)
        return out;
    mine.row[slot] = y;
    const scaler::Picture& s = *j.source;
    const unsigned short* in = (const unsigned short*)(s.first + within(y, s.height) * s.pitch);
    short* wide = (short*)mine.source + MARGIN * 4;
    int from = columns[j.area.left].first, to = columns[j.area.right - 1].first + TAPS;
    if (from < -MARGIN) from = -MARGIN;
    if (to > s.width + MARGIN) to = s.width + MARGIN;
    for (int x = from; x < to; ++x) {
        unsigned p = in[within(x, s.width)];
        unsigned r = p >> 10 & 31, g = p >> 5 & 31, b = p & 31;
        short* o = wide + x * 4;
        o[0] = short(b << 3 | b >> 2);
        o[1] = short(g << 3 | g >> 2);
        o[2] = short(r << 3 | r >> 2);
        o[3] = 0;
    }
    const __m128i round = _mm_set1_epi32(1 << 10);
    for (int x = j.area.left; x < j.area.right; ++x) {
        const Tap& t = columns[x];
        int first = t.first < -MARGIN ? -MARGIN : t.first > s.width + MARGIN - TAPS ? s.width + MARGIN - TAPS : t.first;
        const __m128i* p = (const __m128i*)(wide + first * 4);
        __m128i w = _mm_loadl_epi64((const __m128i*)t.weights);
        __m128i a = _mm_loadu_si128(p), b = _mm_loadu_si128(p + 1);
        __m128i sum = _mm_add_epi32(_mm_madd_epi16(_mm_unpacklo_epi16(a, _mm_srli_si128(a, 8)), _mm_shuffle_epi32(w, 0x00)),
                                    _mm_madd_epi16(_mm_unpacklo_epi16(b, _mm_srli_si128(b, 8)), _mm_shuffle_epi32(w, 0x55)));
        sum = _mm_srai_epi32(_mm_add_epi32(sum, round), 11);
        _mm_storel_epi64((__m128i*)((short*)out + (x - j.area.left) * 4), _mm_packs_epi32(sum, sum));
    }
    return out;
}

void scalePart(void* what, int part, int parts)
{
    const Job& j = *(const Job*)what;
    Lines& mine = lines[part];
    for (int k = 0; k < TAPS; ++k)
        mine.row[k] = 0x7fffffff;
    int count = j.area.bottom - j.area.top, width = j.area.right - j.area.left;
    const __m128i round = _mm_set1_epi32(1 << 16), zero = _mm_setzero_si128();
    for (int y = j.area.top + count * part / parts, end = j.area.top + count * (part + 1) / parts; y < end; ++y) {
        const Tap& t = rows[y];
        const __m128i* in[TAPS];
        for (int k = 0; k < TAPS; ++k)
            in[k] = line(mine, j, t.first + k);
        __m128i w = _mm_loadl_epi64((const __m128i*)t.weights), w01 = _mm_shuffle_epi32(w, 0x00), w23 = _mm_shuffle_epi32(w, 0x55);
        unsigned char* row = j.target->first + y * j.target->pitch;
        unsigned* out32 = (unsigned*)row + j.area.left;
        unsigned short* out16 = (unsigned short*)row + j.area.left;
        for (int x = 0; x < width; x += 2) {            // two pixels at a time
            __m128i a = in[0][x / 2], b = in[1][x / 2], c = in[2][x / 2], d = in[3][x / 2];
            __m128i low = _mm_add_epi32(_mm_madd_epi16(_mm_unpacklo_epi16(a, b), w01), _mm_madd_epi16(_mm_unpacklo_epi16(c, d), w23));
            __m128i high = _mm_add_epi32(_mm_madd_epi16(_mm_unpackhi_epi16(a, b), w01), _mm_madd_epi16(_mm_unpackhi_epi16(c, d), w23));
            __m128i two = _mm_packs_epi32(_mm_srai_epi32(_mm_add_epi32(low, round), 17), _mm_srai_epi32(_mm_add_epi32(high, round), 17));
            __m128i bytes = _mm_packus_epi16(two, zero);
            if (j.target->wide) {
                if (x + 1 < width)
                    _mm_storel_epi64((__m128i*)(out32 + x), bytes);
                else
                    out32[x] = unsigned(_mm_cvtsi128_si32(bytes));
                continue;
            }
            // back to 5 bits: the value nearest to v * 31 / 255
            __m128i five = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(bytes, zero), _mm_set1_epi16(249)),
                                                        _mm_set1_epi16(1014)), 11);
            __m128i packed = _mm_madd_epi16(five, _mm_set_epi16(0, 1024, 32, 1, 0, 1024, 32, 1));
            packed = _mm_add_epi32(packed, _mm_srli_epi64(packed, 32));
            out16[x] = (unsigned short)_mm_cvtsi128_si32(packed);
            if (x + 1 < width)
                out16[x + 1] = (unsigned short)_mm_extract_epi16(packed, 4);
        }
    }
}
}

namespace {
struct CopyJob { const unsigned char* from; unsigned char* to; int fromPitch, toPitch, bytes, rows; };

void copyPart(void* what, int part, int parts)
{
    const CopyJob& j = *(const CopyJob*)what;
    for (int y = j.rows * part / parts, end = j.rows * (part + 1) / parts; y < end; ++y) {
        const unsigned char* from = j.from + y * j.fromPitch;
        unsigned char* to = j.to + y * j.toPitch;
        int i = 0;
        for (; i + 16 <= j.bytes; i += 16)
            _mm_storeu_si128((__m128i*)(to + i), _mm_loadu_si128((const __m128i*)(from + i)));
        for (; i < j.bytes; i += 2)
            *(unsigned short*)(to + i) = *(const unsigned short*)(from + i);
    }
}
}

namespace scaler {
int parts()
{
    if (!begin)
        start();
    return threads + 1;
}

void onAllCores(void (*work)(void*, int, int), void* what)
{
    if (!begin)
        start();
    job = work;
    jobData = what;
    _InterlockedExchange(&nextPart, 0);
    if (threads)
        releaseSemaphore(begin, threads, 0);
    takeParts();
    for (int i = 0; i < threads; ++i)
        waitFor(done, 0xffffffff);
}

void scale(const Picture& source, double x, double y, double step, const Target& target, const Area& area)
{
    if (!begin)
        start();
    if (area.left >= area.right || area.top >= area.bottom || area.left < 0 || area.top < 0 || area.right > MAX_SIZE ||
        area.bottom > MAX_SIZE || source.width > MAX_SIZE)
        return;
    int left = int(x) + area.left, top = int(y) + area.top, width = area.right - area.left, height = area.bottom - area.top;
    if (step == 1 && x == int(x) && y == int(y) && !target.wide && left >= 0 && top >= 0 && left + width <= source.width &&
        top + height <= source.height) {
        CopyJob j = {source.first + top * source.pitch + left * 2, target.first + area.top * target.pitch + area.left * 2,
                     source.pitch, target.pitch, width * 2, height};
        if (width * height < 100000)
            copyPart(&j, 0, 1);
        else
            onAllCores(copyPart, &j);
        return;
    }
    findTaps(columns, area.left, area.right, x, step);
    findTaps(rows, area.top, area.bottom, y, step);
    Job j = {&source, &target, area};
    if ((area.right - area.left) * (area.bottom - area.top) < 20000)
        scalePart(&j, 0, 1);                            // not worth waking the others
    else
        onAllCores(scalePart, &j);
}
}
