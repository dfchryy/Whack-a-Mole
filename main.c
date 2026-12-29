
#include "stm32f4xx.h"
#include <stdint.h>
#include <stdio.h>

/* =========================================
   1. KONFIGURASI SISTEM
   ========================================= */

#define ENABLE_BUZZER  1
#define N              8U
#define WIN_SCORE      23U

#define SCL            8U
#define SDA            9U
#define OLED_ADDR      0x3C

#define OLED_WIDTH     128U
#define OLED_HEIGHT    64U

static const uint8_t pins[N] =
{
    0, 1, 12, 3, 4, 5, 6, 7
};

static const uint32_t limits[] =
{
    3000, 2000, 1000
};

/* Variabel debugging */

volatile uint32_t millis = 0;
volatile uint32_t score = 0;
volatile uint32_t total_round = 0;
volatile uint32_t missed_round = 0;
volatile uint32_t i2c_errors = 0;

volatile uint8_t current_level = 0;
volatile uint8_t current_round = 0;
volatile uint8_t current_target = 0;
volatile uint8_t game_win = 0;
volatile uint8_t game_running = 0;
volatile uint8_t oled_ok = 0;

static uint32_t seed = 123456789U;

static uint8_t framebuffer[1024];


/* =========================================
   2. SYSTICK INTERRUPT
   ========================================= */

void SysTick_Handler(void)
{
    millis++;
}

static void delay_ms(uint32_t n)
{
    uint32_t t = millis;

    while (millis - t < n)
    {
    }
}


/* =========================================
   3. CLOCK 16 MHz
   ========================================= */

static void clock_init(void)
{
    RCC->CR |= 1U;

    while (!(RCC->CR & 2U))
    {
    }

    RCC->CFGR &= ~3U;

    while (RCC->CFGR & 12U)
    {
    }

    RCC->CFGR &= ~((15U << 4) |
                   (7U << 10) |
                   (7U << 13));

    SystemCoreClock = 16000000U;

    SysTick_Config(16000U);
}


/* =========================================
   4. LED
   PA0 - PA7
   ========================================= */

static void off(void)
{
    GPIOA->BSRR = 0x00FF0000U;
}

static void led(uint8_t i)
{
    off();

    GPIOA->BSRR = 1U << i;
}

static void blink(unsigned n)
{
    while (n--)
    {
        GPIOA->BSRR = 255U;

        delay_ms(200);

        off();

        delay_ms(200);
    }
}


/* =========================================
   5. GPIO INIT
   ========================================= */

static void gpio_init(void)
{
    RCC->AHB1ENR |= 3U;

    (void)RCC->AHB1ENR;

    off();

    /* PA0 - PA7 output */

    GPIOA->MODER =
        (GPIOA->MODER & ~0xFFFFU)
        | 0x5555U;

    GPIOA->OTYPER &= ~255U;

    GPIOA->PUPDR &= ~0xFFFFU;

    /* Push button input pull-up */

    for (unsigned i = 0; i < N; i++)
    {
        unsigned s = 2U * pins[i];

        GPIOB->MODER &= ~(3U << s);

        GPIOB->PUPDR =
            (GPIOB->PUPDR & ~(3U << s))
            | (1U << s);
    }
}


/* =========================================
   6. PUSH BUTTON
   ========================================= */

static uint8_t raw(void)
{
    uint8_t b = 0;

    for (unsigned i = 0; i < N; i++)
    {
        if (!(GPIOB->IDR & (1U << pins[i])))
        {
            b |= 1U << i;
        }
    }

    return b;
}


/* Debounce 25 ms */

static uint8_t pressed(void)
{
    static uint8_t last = 0;
    static uint8_t stable = 0;
    static uint32_t changed[N] = {0};

    uint8_t b = raw();
    uint8_t event = 0;

    for (unsigned i = 0; i < N; i++)
    {
        uint8_t m = 1U << i;

        if ((b ^ last) & m)
        {
            changed[i] = millis;
        }

        if ((millis - changed[i] >= 25U)
            && ((b ^ stable) & m))
        {
            stable ^= m;

            event |= b & m;
        }
    }

    last = b;

    return event;
}


/* Tunggu semua tombol dilepas */

static void release(void)
{
    uint32_t t = millis;

    while (millis - t < 30U)
    {
        pressed();

        if (raw())
        {
            t = millis;
        }
    }
}


/* =========================================
   7. BUZZER PWM
   PB10 - TIM2 CH3 - AF1
   ========================================= */

static void buzzer_init(void)
{
    if (!ENABLE_BUZZER)
    {
        return;
    }

    RCC->APB1ENR |= 1U;

    (void)RCC->APB1ENR;

    /* PB10 alternate function */

    GPIOB->MODER =
        (GPIOB->MODER & ~(3U << 20))
        | (2U << 20);

    GPIOB->OTYPER &= ~(1U << 10);

    GPIOB->PUPDR &= ~(3U << 20);

    /* Alternate Function 1 */

    GPIOB->AFR[1] =
        (GPIOB->AFR[1] & ~(15U << 8))
        | (1U << 8);

    TIM2->CR1 = 0;

    TIM2->PSC = 15;

    TIM2->ARR = 499;

    TIM2->CCR3 = 0;

    /* PWM Mode 1 */

    TIM2->CCMR2 =
        (6U << 4) | (1U << 3);

    TIM2->CCER = 1U << 8;

    TIM2->EGR = 1U;

    TIM2->CR1 = 1U;
}


/* =========================================
   8. NADA BUZZER
   ========================================= */

static void note(uint32_t hz, uint32_t ms)
{
    if (ENABLE_BUZZER && hz)
    {
        TIM2->ARR = 1000000U / hz - 1U;

        TIM2->CCR3 = (TIM2->ARR + 1U) / 2U;

        TIM2->EGR = 1U;
    }

    delay_ms(ms);

    if (ENABLE_BUZZER)
    {
        TIM2->CCR3 = 0;

        TIM2->EGR = 1U;
    }

    delay_ms(40);
}


/* =========================================
   9. SOUND EFFECT
   ========================================= */

static void sound_start(void)
{
    note(2000, 100);
    note(2500, 100);
    note(3000, 250);
}

static void sound_level(void)
{
    note(2000, 150);
    note(3000, 250);
}

static void sound_over(void)
{
    note(3000, 150);
    note(2500, 150);
    note(2000, 300);
}

static void sound_win(void)
{
    note(2000, 150);
    note(2300, 150);
    note(2600, 150);
    note(3000, 400);
}

static void sound_lose(void)
{
    note(2800, 180);
    note(2400, 180);
    note(2000, 180);
    note(1500, 450);
}


/* =========================================
   10. SOFTWARE I2C
   PB8 = SCL
   PB9 = SDA
   ========================================= */

static void hi(unsigned p)
{
    GPIOB->BSRR = 1U << p;
}

static void lo(unsigned p)
{
    GPIOB->BSRR = 1U << (p + 16U);
}

static void pause_i2c(void)
{
    for (volatile unsigned i = 0; i < 40; i++)
    {
    }
}

static int scl_high(void)
{
    hi(SCL);

    for (unsigned i = 0; i < 2000; i++)
    {
        if (GPIOB->IDR & (1U << SCL))
        {
            pause_i2c();

            return 1;
        }
    }

    return 0;
}

static void i2c_init(void)
{
    hi(SCL);

    hi(SDA);

    /* Open drain */

    GPIOB->OTYPER |=
        (1U << SCL) | (1U << SDA);

    /* PB8 dan PB9 output */

    GPIOB->MODER =
        (GPIOB->MODER & ~(15U << 16))
        | (5U << 16);

    /* Internal pull-up */

    GPIOB->PUPDR =
        (GPIOB->PUPDR & ~(15U << 16))
        | (5U << 16);
}


/* I2C START */

static int start(void)
{
    hi(SDA);

    if (!scl_high()
        || !(GPIOB->IDR & (1U << SDA)))
    {
        return 0;
    }

    lo(SDA);

    pause_i2c();

    lo(SCL);

    return 1;
}


/* I2C STOP */

static void stop(void)
{
    lo(SDA);

    pause_i2c();

    scl_high();

    hi(SDA);

    pause_i2c();
}


/* Kirim byte dan baca ACK */

static int byte(uint8_t b)
{
    for (unsigned i = 0; i < 8; i++)
    {
        if (b & 128U)
        {
            hi(SDA);
        }
        else
        {
            lo(SDA);
        }

        pause_i2c();

        if (!scl_high())
        {
            return 0;
        }

        lo(SCL);

        b <<= 1;
    }

    hi(SDA);

    pause_i2c();

    if (!scl_high())
    {
        return 0;
    }

    int ack = !(GPIOB->IDR & (1U << SDA));

    lo(SCL);

    return ack;
}


/* Transmisi I2C OLED */

static int oled_tx(uint8_t control,
                   const uint8_t *data,
                   unsigned n)
{
    int ok = start();

    if (ok)
    {
        ok = byte(OLED_ADDR << 1);
    }

    if (ok)
    {
        ok = byte(control);
    }

    for (unsigned i = 0; i < n && ok; i++)
    {
        ok = byte(data[i]);
    }

    stop();

    if (!ok)
    {
        i2c_errors++;
        oled_ok = 0;
    }

    return ok;
}


/* =========================================
   11. DRIVER OLED SSD1306
   ========================================= */

static void oled_cmd(uint8_t cmd)
{
    if (oled_ok)
    {
        oled_tx(0x00, &cmd, 1);
    }
}


/* Bersihkan framebuffer */

static void oled_clear(void)
{
    for (unsigned i = 0; i < 1024; i++)
    {
        framebuffer[i] = 0;
    }
}


/* Kirim satu halaman OLED */

static void oled_page(unsigned page)
{
    if (!oled_ok || page >= 8)
    {
        return;
    }

    uint8_t address[] =
    {
        0x21, 0x00, 0x7F,
        0x22, (uint8_t)page, (uint8_t)page
    };

    if (oled_tx(0x00, address, sizeof address))
    {
        oled_tx(0x40,
                &framebuffer[page * 128U],
                128U);
    }
}


/* Update seluruh OLED */

static void oled_update(void)
{
    for (unsigned page = 0; page < 8; page++)
    {
        oled_page(page);
    }
}


/* Inisialisasi SSD1306 */

static void oled_init(void)
{
    static const uint8_t init[] =
    {
        0xAE,       /* Display OFF */

        0xD5, 0x80, /* Clock */

        0xA8, 0x3F, /* Multiplex 64 */

        0xD3, 0x00, /* Display offset */

        0x40,       /* Start line */

        0x8D, 0x14, /* Charge pump ON */

        0x20, 0x00, /* Horizontal addressing */

        0xA1,       /* Segment remap */

        0xC8,       /* COM scan direction */

        0xDA, 0x12, /* COM pins */

        0x81, 0x7F, /* Contrast */

        0xD9, 0xF1, /* Precharge */

        0xDB, 0x40, /* VCOMH */

        0xA4,       /* Display RAM */

        0xA6,       /* Normal display */

        0x2E,       /* Stop scrolling */

        0xAF        /* Display ON */
    };

    delay_ms(100);

    oled_ok = 1;

    oled_tx(0x00, init, sizeof init);

    oled_clear();

    oled_update();
}


/* =========================================
   12. FONT OLED 5x7
   ========================================= */

static const uint8_t font_num[10][5] =
{
    {0x3E,0x51,0x49,0x45,0x3E},
    {0x00,0x42,0x7F,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46},
    {0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10},
    {0x27,0x45,0x45,0x45,0x39},
    {0x3C,0x4A,0x49,0x49,0x30},
    {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},
    {0x06,0x49,0x49,0x29,0x1E}
};

static const uint8_t font_abc[26][5] =
{
    {0x7E,0x11,0x11,0x11,0x7E}, /* A */
    {0x7F,0x49,0x49,0x49,0x36}, /* B */
    {0x3E,0x41,0x41,0x41,0x22}, /* C */
    {0x7F,0x41,0x41,0x22,0x1C}, /* D */
    {0x7F,0x49,0x49,0x49,0x41}, /* E */
    {0x7F,0x09,0x09,0x09,0x01}, /* F */
    {0x3E,0x41,0x49,0x49,0x7A}, /* G */
    {0x7F,0x08,0x08,0x08,0x7F}, /* H */
    {0x00,0x41,0x7F,0x41,0x00}, /* I */
    {0x20,0x40,0x41,0x3F,0x01}, /* J */
    {0x7F,0x08,0x14,0x22,0x41}, /* K */
    {0x7F,0x40,0x40,0x40,0x40}, /* L */
    {0x7F,0x02,0x0C,0x02,0x7F}, /* M */
    {0x7F,0x04,0x08,0x10,0x7F}, /* N */
    {0x3E,0x41,0x41,0x41,0x3E}, /* O */
    {0x7F,0x09,0x09,0x09,0x06}, /* P */
    {0x3E,0x41,0x51,0x21,0x5E}, /* Q */
    {0x7F,0x09,0x19,0x29,0x46}, /* R */
    {0x46,0x49,0x49,0x49,0x31}, /* S */
    {0x01,0x01,0x7F,0x01,0x01}, /* T */
    {0x3F,0x40,0x40,0x40,0x3F}, /* U */
    {0x1F,0x20,0x40,0x20,0x1F}, /* V */
    {0x3F,0x40,0x38,0x40,0x3F}, /* W */
    {0x63,0x14,0x08,0x14,0x63}, /* X */
    {0x07,0x08,0x70,0x08,0x07}, /* Y */
    {0x61,0x51,0x49,0x45,0x43}  /* Z */
};


/* Mengambil data karakter */

static const uint8_t *font_get(char c)
{
    static const uint8_t space[5] =
        {0,0,0,0,0};

    static const uint8_t colon[5] =
        {0,0x36,0x36,0,0};

    static const uint8_t slash[5] =
        {0x20,0x10,0x08,0x04,0x02};

    static const uint8_t dash[5] =
        {0x08,0x08,0x08,0x08,0x08};

    if (c >= '0' && c <= '9')
    {
        return font_num[c - '0'];
    }

    if (c >= 'A' && c <= 'Z')
    {
        return font_abc[c - 'A'];
    }

    if (c == ':')
    {
        return colon;
    }

    if (c == '/')
    {
        return slash;
    }

    if (c == '-')
    {
        return dash;
    }

    return space;
}


/* =========================================
   13. MENAMPILKAN TEKS OLED
   ========================================= */

static void oled_char(unsigned x,
                      unsigned page,
                      char c)
{
    if (page >= 8 || x >= 128)
    {
        return;
    }

    const uint8_t *f = font_get(c);

    for (unsigned i = 0; i < 5; i++)
    {
        if (x + i < 128)
        {
            framebuffer[page * 128 + x + i] =
                f[i];
        }
    }

    if (x + 5 < 128)
    {
        framebuffer[page * 128 + x + 5] = 0;
    }
}

static void oled_text(unsigned x,
                      unsigned page,
                      const char *s)
{
    while (*s && x + 5 < 128)
    {
        oled_char(x, page, *s++);

        x += 6;
    }
}


/* Teks rata tengah */

static void oled_center(unsigned page,
                        const char *s)
{
    unsigned n = 0;

    while (s[n])
    {
        n++;
    }

    unsigned x = 0;

    if (n * 6U < 128U)
    {
        x = (128U - n * 6U) / 2U;
    }

    oled_text(x, page, s);
}


/* Garis horizontal */

static void oled_line(unsigned page)
{
    if (page >= 8)
    {
        return;
    }

    for (unsigned i = 0; i < 128; i++)
    {
        framebuffer[page * 128 + i] = 0x01;
    }
}


/* Tampilan umum */

static void screen(const char *a,
                   const char *b)
{
    oled_clear();

    oled_center(1, "WHACK A MOLE");

    oled_line(2);

    oled_center(4, a);

    oled_center(6, b);

    oled_update();
}


/* =========================================
   14. TAMPILAN GAME OLED
   ========================================= */

static void game_display(unsigned sec)
{
    char a[24];

    oled_clear();

    oled_center(0, "WHACK A MOLE");

    oled_line(1);

    snprintf(a, sizeof a,
             "LEVEL : %u",
             (unsigned)current_level);

    oled_text(5, 2, a);

    snprintf(a, sizeof a,
             "ROUND : %02u/10",
             (unsigned)current_round);

    oled_text(5, 3, a);

    snprintf(a, sizeof a,
             "SCORE : %02lu/30",
             (unsigned long)score);

    oled_text(5, 4, a);

    snprintf(a, sizeof a,
             "TIME  : %u S", sec);

    oled_text(5, 6, a);

    oled_update();
}


/* Update waktu saja agar lebih cepat */

static void game_time(unsigned sec)
{
    char a[24];

    for (unsigned i = 0; i < 128; i++)
    {
        framebuffer[6U * 128U + i] = 0;
    }

    snprintf(a, sizeof a,
             "TIME  : %u S", sec);

    oled_text(5, 6, a);

    oled_page(6);
}


/* =========================================
   15. RANDOM TARGET XORSHIFT32
   ========================================= */

static uint8_t target_next(uint8_t prev)
{
    uint8_t t;

    do
    {
        seed ^= seed << 13;

        seed ^= seed >> 17;

        seed ^= seed << 5;

        t = seed % N;

    } while (t == prev);

    return t;
}


/* =========================================
   16. LOGIKA SATU ROUND
   ========================================= */

static void round_play(uint8_t t,
                       uint32_t limit)
{
    unsigned sec = limit / 1000U;

    unsigned last = sec;

    game_display(sec);

    pressed();

    /* Blokir tombol yang sudah ditahan */

    uint8_t blocked = raw();

    current_target = t + 1U;

    led(t);

    uint32_t begin = millis;

    int correct = 0;

    while (millis - begin < limit)
    {
        uint8_t p = pressed();

        blocked &= raw();

        p &= ~blocked;

        uint32_t elapsed = millis - begin;

        if (elapsed >= limit)
        {
            break;
        }

        if (p)
        {
            correct = (p == (1U << t));

            break;
        }

        sec = (limit - elapsed + 999U)
              / 1000U;

        if (sec != last)
        {
            game_time(sec);

            last = sec;
        }
    }

    off();

    total_round++;

    if (correct)
    {
        score++;

        note(3000, 80);
    }
    else
    {
        missed_round++;

        note(1500, 150);
    }

    /* Jeda antar target */

    uint32_t gap = millis;

    while (millis - gap < 250U)
    {
        pressed();
    }
}


/* =========================================
   17. LOGIKA GAME UTAMA
   ========================================= */

static void play(void)
{
    score = 0;

    total_round = 0;

    missed_round = 0;

    game_win = 0;

    game_running = 1;

    current_level = 0;

    current_round = 0;

    current_target = 0;

    uint8_t prev = 255;

    screen("GAME START", "GET READY");

    sound_start();

    /* Animasi LED awal */

    for (unsigned i = 0; i < N; i++)
    {
        led(i);

        delay_ms(100);
    }

    off();

    /* Perulangan 3 level */

    for (unsigned l = 1; l <= 3; l++)
    {
        current_level = l;

        current_round = 0;

        char b[24];

        snprintf(b, sizeof b,
                 "LEVEL %u", l);

        screen(b, "GET READY");

        if (l > 1)
        {
            sound_level();
        }

        blink(l);

        delay_ms(500);

        /* 10 kesempatan per level */

        for (unsigned r = 1; r <= 10; r++)
        {
            current_round = r;

            prev = target_next(prev);

            round_play(prev, limits[l - 1]);
        }
    }

    /* Game over */

    game_running = 0;

    current_target = 0;

    game_win = score >= WIN_SCORE;

    char b[24];

    snprintf(b, sizeof b,
             "SCORE: %02lu/30",
             (unsigned long)score);

    screen("GAME OVER", b);

    sound_over();

    delay_ms(500);

    /* Tampilkan hasil akhir */

    screen(game_win ? "YOU WIN" : "YOU LOSE",
           b);

    if (game_win)
    {
        sound_win();

        blink(3);
    }
    else
    {
        sound_lose();

        /* LED berjalan mundur */

        for (int i = N - 1; i >= 0; i--)
        {
            led(i);

            delay_ms(180);
        }

        off();
    }

    oled_center(7, "PRESS TO RESTART");

    oled_page(7);
}


/* =========================================
   18. PROGRAM UTAMA
   ========================================= */

int main(void)
{
    clock_init();

    gpio_init();

    buzzer_init();

    i2c_init();

    oled_init();

    screen("PRESS BUTTON", "TO START");

    while (1)
    {
        release();

        /* Tunggu tombol start */

        while (!pressed())
        {
        }

        /* Perbarui seed random */

        seed ^= millis;

        if (!seed)
        {
            seed = 123456789U;
        }

        release();

        /* Jalankan game */

        play();
    }
}
