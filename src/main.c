#include <stdio.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/adc.h"

// CONFIGURACIÓN DE PINES DEL SISTEMA

// Botones de control de dirección
#define PIN_BTN_DER      25
#define PIN_BTN_IZQ      33

// LEDs indicadores de dirección
#define PIN_LED_VERDE    15
#define PIN_LED_ROJO     14

// Segmentos del display 7 segmentos
#define PIN_SEG_A        23
#define PIN_SEG_B        22
#define PIN_SEG_C        21
#define PIN_SEG_D        19
#define PIN_SEG_E        18
#define PIN_SEG_F        5
#define PIN_SEG_G        17

// Pines de control de los dígitos (ánodo común)
#define PIN_DIG_CENTENAS 16
#define PIN_DIG_DECENAS  4
#define PIN_DIG_UNIDADES 32

// Puente H para el motor
#define PIN_HS_LEFT      12
#define PIN_LS_LEFT      26
#define PIN_HS_RIGHT     13
#define PIN_LS_RIGHT     27

// Entrada analógica (potenciómetro)
#define ADC_CHANNEL      ADC1_CHANNEL_6

// Configuración PWM
#define PWM_FREQ_HZ      5000
#define PWM_RESOLUTION   LEDC_TIMER_8_BIT
#define PWM_MODE         LEDC_HIGH_SPEED_MODE
#define PWM_TIMER        LEDC_TIMER_0
#define PWM_CHANNEL_L    LEDC_CHANNEL_0
#define PWM_CHANNEL_R    LEDC_CHANNEL_1
#define PWM_DUTY_MAX     255

// Tiempos del sistema
#define SAFE_REVERSE_MS  300
#define DISPLAY_DELAY_MS 2
#define BUTTON_DELAY_MS  20


// DEFINICIÓN DE DIRECCIÓN DEL MOTOR

typedef enum
{
    GIRO_DERECHA = 0,
    GIRO_IZQUIERDA
} direccion_motor_t;


// VARIABLES GLOBALES 

static volatile int velocidad_porcentaje = 0;   // 0–100%
static volatile int valor_pwm            = 0;   // 0–255
static volatile direccion_motor_t direccion_actual   = GIRO_DERECHA;
static volatile direccion_motor_t direccion_deseada  = GIRO_DERECHA;


// TABLA DE NÚMEROS PARA DISPLAY (ánodo común)

static const uint8_t digits_map[10][7] = {
    {0,0,0,0,0,0,1}, {1,0,0,1,1,1,1}, {0,0,1,0,0,1,0},
    {0,0,0,0,1,1,0}, {1,0,0,1,1,0,0}, {0,1,0,0,1,0,0},
    {0,1,0,0,0,0,0}, {0,0,0,1,1,1,1}, {0,0,0,0,0,0,0},
    {0,0,0,0,1,0,0}
};


// CONFIGURACIÓN DE GPIO
static void gpio_init_all(void)
{
    // Configura salidas (LEDs, display, puente H)
    gpio_config_t out_conf = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask =
            (1ULL << PIN_LED_VERDE) |
            (1ULL << PIN_LED_ROJO)  |
            (1ULL << PIN_SEG_A) |
            (1ULL << PIN_SEG_B) |
            (1ULL << PIN_SEG_C) |
            (1ULL << PIN_SEG_D) |
            (1ULL << PIN_SEG_E) |
            (1ULL << PIN_SEG_F) |
            (1ULL << PIN_SEG_G) |
            (1ULL << PIN_DIG_CENTENAS) |
            (1ULL << PIN_DIG_DECENAS) |
            (1ULL << PIN_DIG_UNIDADES) |
            (1ULL << PIN_HS_LEFT) |
            (1ULL << PIN_HS_RIGHT),
    };
    gpio_config(&out_conf);

    // Configura entradas (botones)
    gpio_config_t in_conf = {
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << PIN_BTN_DER) | (1ULL << PIN_BTN_IZQ),
    };
    gpio_config(&in_conf);
}


// CONFIGURACIÓN ADC (potenciómetro)
static void adc_init_all(void)
{
    adc1_config_width(ADC_WIDTH_BIT_12);
    adc1_config_channel_atten(ADC_CHANNEL, ADC_ATTEN_DB_11);
}


// CONFIGURACIÓN PWM (control de velocidad)
static void pwm_init_all(void)
{
    ledc_timer_config_t timer_conf = {
        .speed_mode = PWM_MODE,
        .timer_num = PWM_TIMER,
        .duty_resolution = PWM_RESOLUTION,
        .freq_hz = PWM_FREQ_HZ,
    };
    ledc_timer_config(&timer_conf);

    // Canal izquierdo
    ledc_channel_config_t ch_left = {
        .gpio_num = PIN_LS_LEFT,
        .speed_mode = PWM_MODE,
        .channel = PWM_CHANNEL_L,
        .timer_sel = PWM_TIMER
    };
    ledc_channel_config(&ch_left);

    // Canal derecho
    ledc_channel_config_t ch_right = {
        .gpio_num = PIN_LS_RIGHT,
        .speed_mode = PWM_MODE,
        .channel = PWM_CHANNEL_R,
        .timer_sel = PWM_TIMER
    };
    ledc_channel_config(&ch_right);
}


// FUNCIONES DEL DISPLAY (multiplexado)
static void apagar_digitos(void)
{
    gpio_set_level(PIN_DIG_CENTENAS, 1);
    gpio_set_level(PIN_DIG_DECENAS,  1);
    gpio_set_level(PIN_DIG_UNIDADES, 1);
}

static void habilitar_digito(int d)
{
    apagar_digitos();
    if (d == 0) gpio_set_level(PIN_DIG_CENTENAS, 0);
    if (d == 1) gpio_set_level(PIN_DIG_DECENAS,  0);
    if (d == 2) gpio_set_level(PIN_DIG_UNIDADES, 0);
}

static void set_segments(int num)
{
    gpio_set_level(PIN_SEG_A, digits_map[num][0]);
    gpio_set_level(PIN_SEG_B, digits_map[num][1]);
    gpio_set_level(PIN_SEG_C, digits_map[num][2]);
    gpio_set_level(PIN_SEG_D, digits_map[num][3]);
    gpio_set_level(PIN_SEG_E, digits_map[num][4]);
    gpio_set_level(PIN_SEG_F, digits_map[num][5]);
    gpio_set_level(PIN_SEG_G, digits_map[num][6]);
}

// Tarea que actualiza el display constantemente
static void display_task(void *pv)
{
    int d = 0;

    while (1)
    {
        int c = velocidad_porcentaje / 100;
        int de = (velocidad_porcentaje / 10) % 10;
        int u = velocidad_porcentaje % 10;

        if (d == 0 && velocidad_porcentaje >= 100)
        {
            set_segments(c);
            habilitar_digito(0);
        }
        else if (d == 1 && velocidad_porcentaje >= 10)
        {
            set_segments(de);
            habilitar_digito(1);
        }
        else if (d == 2)
        {
            set_segments(u);
            habilitar_digito(2);
        }
        else
        {
            apagar_digitos();
        }

        d = (d + 1) % 3;
        vTaskDelay(pdMS_TO_TICKS(DISPLAY_DELAY_MS));
    }
}


// CONTROL DEL MOTOR
static void motor_off(void)
{
    gpio_set_level(PIN_HS_LEFT, 0);
    gpio_set_level(PIN_HS_RIGHT, 0);

    ledc_set_duty(PWM_MODE, PWM_CHANNEL_L, 0);
    ledc_set_duty(PWM_MODE, PWM_CHANNEL_R, 0);
    ledc_update_duty(PWM_MODE, PWM_CHANNEL_L);
    ledc_update_duty(PWM_MODE, PWM_CHANNEL_R);
}

// Actualiza LEDs según dirección
static void update_leds(direccion_motor_t dir)
{
    gpio_set_level(PIN_LED_VERDE, dir == GIRO_DERECHA);
    gpio_set_level(PIN_LED_ROJO,  dir == GIRO_IZQUIERDA);
}

// Aplica dirección y velocidad al motor
static void apply_motor(direccion_motor_t dir, int pwm)
{
    motor_off();
    if (pwm <= 0) return;

    if (dir == GIRO_DERECHA)
    {
        gpio_set_level(PIN_HS_LEFT, 1);
        ledc_set_duty(PWM_MODE, PWM_CHANNEL_R, pwm);
        ledc_update_duty(PWM_MODE, PWM_CHANNEL_R);
    }
    else
    {
        gpio_set_level(PIN_HS_RIGHT, 1);
        ledc_set_duty(PWM_MODE, PWM_CHANNEL_L, pwm);
        ledc_update_duty(PWM_MODE, PWM_CHANNEL_L);
    }
}

// Cambio seguro de dirección
static void safe_change_direction(direccion_motor_t new_dir)
{
    if (new_dir == direccion_actual) return;

    motor_off();
    vTaskDelay(pdMS_TO_TICKS(SAFE_REVERSE_MS));

    direccion_actual = new_dir;
    update_leds(direccion_actual);
    apply_motor(direccion_actual, valor_pwm);
}


// TAREA ADC (lee potenciómetro)
static void adc_task(void *pv)
{
    while (1)
    {
        int raw = adc1_get_raw(ADC_CHANNEL);

        velocidad_porcentaje = (raw * 100) / 4095;
        valor_pwm = (velocidad_porcentaje * PWM_DUTY_MAX) / 100;

        apply_motor(direccion_actual, valor_pwm);

        vTaskDelay(pdMS_TO_TICKS(20));
    }
}


// TAREA BOTONES
static void button_task(void *pv)
{
    bool last_der = true;
    bool last_izq = true;

    while (1)
    {
        bool der = gpio_get_level(PIN_BTN_DER);
        bool izq = gpio_get_level(PIN_BTN_IZQ);

        if (last_der && !der) direccion_deseada = GIRO_DERECHA;
        if (last_izq && !izq) direccion_deseada = GIRO_IZQUIERDA;

        if (direccion_deseada != direccion_actual)
            safe_change_direction(direccion_deseada);

        last_der = der;
        last_izq = izq;

        vTaskDelay(pdMS_TO_TICKS(BUTTON_DELAY_MS));
    }
}


// FUNCIÓN PRINCIPAL
void app_main(void)
{
    gpio_init_all();
    adc_init_all();
    pwm_init_all();

    update_leds(direccion_actual);
    motor_off();
    apagar_digitos();

    xTaskCreate(display_task, "display", 2048, NULL, 1, NULL);
    xTaskCreate(adc_task, "adc", 2048, NULL, 1, NULL);
    xTaskCreate(button_task, "btn", 2048, NULL, 1, NULL);
}