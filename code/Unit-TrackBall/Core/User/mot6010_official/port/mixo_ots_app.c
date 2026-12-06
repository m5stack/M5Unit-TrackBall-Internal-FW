#include "mixo_ots_app.h"

#include <stdbool.h>

#include "main.h"
#include "mixo_gpio_i2c.h"
#include "mixo_hal.h"
#include "mixo_hal_timer.h"
#include "mixo_ots_access.h"
#include "mixo_ots_driver.h"

#define MIXO_OTS_I2C_ADDR_7BIT       (0x74U)
#define MIXO_OTS_POLL_PERIOD_MS      (10U)
#define MIXO_OTS_IDLE_POLL_LIMIT     (20U)
#define MIXO_OTS_MOTION_FLAG         (0x80U)
#define MIXO_OTS_OVERFLOW_MASK       (0x18U)
#define MIXO_OTS_INIT_RETRY_COUNT    (3U)
#define MIXO_OTS_INIT_RETRY_DELAY_MS (10U)

/* Default user-level axis mapping: X/Y swapped, neither axis inverted (0x04). */
#define MIXO_OTS_DEFAULT_AXIS_CONFIG (0x04U)

volatile mixo_ots_data_t mixo_ots_data;

static uint32_t last_poll_ms;
static volatile uint8_t irq_pending;
static uint8_t polling_active;
static uint8_t sensor_initialized;
static uint16_t idle_poll_count;
static volatile uint8_t sensor_init_status;
static volatile uint8_t reinitialize_pending;
static volatile uint8_t axis_config_pending;
static volatile uint8_t axis_config_request;
static volatile uint8_t i2c_error_clear_pending;
static volatile uint8_t accum_clear_pending;
static volatile uint8_t motion_clear_pending;
static volatile uint8_t resolution_pending;
static volatile uint8_t resolution_request;
static uint32_t last_env_ms;
static uint8_t axis_config;

/* Overflow FIFO: the main loop enqueues, the I2C callbacks peek and pop. */
static volatile int16_t ovf_dx[MIXO_OTS_OVERFLOW_FIFO_LEN];
static volatile int16_t ovf_dy[MIXO_OTS_OVERFLOW_FIFO_LEN];
static volatile uint8_t ovf_head;
static volatile uint8_t ovf_tail;
static volatile uint8_t ovf_count;

static int32_t mixo_ots_accumulate_saturated(int32_t accumulated, int16_t delta)
{
    int32_t delta32 = (int32_t)delta;

    if ((delta32 > 0) && (accumulated > (INT32_MAX - delta32))) {
        return INT32_MAX;
    }
    if ((delta32 < 0) && (accumulated < (INT32_MIN - delta32))) {
        return INT32_MIN;
    }

    return accumulated + delta32;
}

static void mixo_ots_update_data(int16_t dx, int16_t dy, uint8_t ready)
{
    __disable_irq();
    mixo_ots_data.dx = dx;
    mixo_ots_data.dy = dy;
    if (ready != 0U) {
        mixo_ots_data.dx_accum = mixo_ots_accumulate_saturated(mixo_ots_data.dx_accum, dx);
        mixo_ots_data.dy_accum = mixo_ots_accumulate_saturated(mixo_ots_data.dy_accum, dy);
    }
    mixo_ots_data.ready = ready;
    if (ready != 0U) {
        mixo_ots_data.ready_generation++;
        mixo_ots_data.dx_accum_generation++;
        mixo_ots_data.dy_accum_generation++;
    }
    __enable_irq();
}

static void mixo_ots_clear_motion_data(void)
{
    __disable_irq();
    mixo_ots_data.dx       = 0;
    mixo_ots_data.dy       = 0;
    mixo_ots_data.dx_accum = 0;
    mixo_ots_data.dy_accum = 0;
    mixo_ots_data.ready    = 0U;
    mixo_ots_data.ready_generation++;
    mixo_ots_data.dx_accum_generation++;
    mixo_ots_data.dy_accum_generation++;
    __enable_irq();
}

static void mixo_ots_clear_accum(void)
{
    __disable_irq();
    mixo_ots_data.dx_accum = 0;
    mixo_ots_data.dy_accum = 0;
    mixo_ots_data.dx_accum_generation++;
    mixo_ots_data.dy_accum_generation++;
    __enable_irq();
}

static void mixo_ots_clear_motion_delta(void)
{
    __disable_irq();
    mixo_ots_data.dx    = 0;
    mixo_ots_data.dy    = 0;
    mixo_ots_data.ready = 0U;
    mixo_ots_data.ready_generation++;
    __enable_irq();
}

static void mixo_ots_record_overflow(int16_t dx, int16_t dy)
{
    __disable_irq();
    if (ovf_count == MIXO_OTS_OVERFLOW_FIFO_LEN) {
        /* Queue full: drop the oldest entry to make room for the newest. */
        ovf_head = (uint8_t)((ovf_head + 1U) % MIXO_OTS_OVERFLOW_FIFO_LEN);
    } else {
        ovf_count++;
    }
    ovf_dx[ovf_tail] = dx;
    ovf_dy[ovf_tail] = dy;
    ovf_tail         = (uint8_t)((ovf_tail + 1U) % MIXO_OTS_OVERFLOW_FIFO_LEN);
    __enable_irq();
}

uint8_t mixo_ots_overflow_count(void)
{
    return ovf_count;
}

uint8_t mixo_ots_overflow_peek(uint8_t n, uint8_t *out)
{
    uint8_t index;
    uint8_t slot;
    uint16_t raw;

    if (out == NULL) {
        return 0U;
    }

    __disable_irq();
    if (n > ovf_count) {
        n = ovf_count;
    }
    for (index = 0U; index < n; index++) {
        slot                                             = (uint8_t)((ovf_head + index) % MIXO_OTS_OVERFLOW_FIFO_LEN);
        raw                                              = (uint16_t)ovf_dx[slot];
        out[(index * MIXO_OTS_OVERFLOW_ENTRY_SIZE) + 0U] = (uint8_t)(raw & 0xFFU);
        out[(index * MIXO_OTS_OVERFLOW_ENTRY_SIZE) + 1U] = (uint8_t)((raw >> 8) & 0xFFU);
        raw                                              = (uint16_t)ovf_dy[slot];
        out[(index * MIXO_OTS_OVERFLOW_ENTRY_SIZE) + 2U] = (uint8_t)(raw & 0xFFU);
        out[(index * MIXO_OTS_OVERFLOW_ENTRY_SIZE) + 3U] = (uint8_t)((raw >> 8) & 0xFFU);
    }
    __enable_irq();

    return n;
}

void mixo_ots_overflow_pop(uint8_t n)
{
    __disable_irq();
    if (n > ovf_count) {
        n = ovf_count;
    }
    ovf_head  = (uint8_t)((ovf_head + n) % MIXO_OTS_OVERFLOW_FIFO_LEN);
    ovf_count = (uint8_t)(ovf_count - n);
    __enable_irq();
}

void mixo_ots_overflow_flush(void)
{
    __disable_irq();
    ovf_head  = 0U;
    ovf_tail  = 0U;
    ovf_count = 0U;
    __enable_irq();
}

static void mixo_ots_power_on(void)
{
    HAL_GPIO_WritePin(EN_1V8_GPIO_Port, EN_1V8_Pin, GPIO_PIN_SET);
    HAL_Delay(10U);
    HAL_GPIO_WritePin(EN_3V3_GPIO_Port, EN_3V3_Pin, GPIO_PIN_SET);
    HAL_Delay(10U);
}

static void mixo_ots_start_polling(void)
{
    mixo_ots_mot_exti_deinit();
    polling_active  = 1U;
    idle_poll_count = 0U;
    last_poll_ms    = 0U;
}

static uint8_t mixo_ots_try_init(void)
{
    if (mixo_ots_init() != 0) {
        return 0U;
    }

    if (mixo_ots_forced_clear_int() != 0) {
        return 0U;
    }
    if (mixo_ots_apply_axis_config(axis_config) != 0) {
        return 0U;
    }
    mixo_ots_data.res_x      = MIXO_OTS_RES_DEFAULT;
    mixo_ots_data.res_y      = MIXO_OTS_RES_DEFAULT;
    mixo_ots_data.res_status = MIXO_OTS_RES_STATUS_IDLE;
    mixo_ots_overflow_flush();
    mixo_ots_mot_exti_init();
    /* A motion edge may occur between status clearing and EXTI enable. */
    if (mixo_hal_get_mot_level()) {
        mixo_ots_mot_exti_deinit();
        irq_pending = 1U;
    }
    return 1U;
}

static void mixo_ots_pending_service(void)
{
    int config_result;
    uint8_t initialized;
    uint8_t requested_axis_config;
    uint8_t axis_request_pending;
    uint8_t reinitialize_requested;
    uint8_t error_clear_requested;
    uint8_t accum_clear_requested;
    uint8_t motion_clear_requested;
    uint8_t resolution_requested;
    uint8_t requested_res;
    int resolution_result;

    if ((reinitialize_pending == 0U) && (axis_config_pending == 0U) && (i2c_error_clear_pending == 0U) &&
        (accum_clear_pending == 0U) && (motion_clear_pending == 0U) && (resolution_pending == 0U)) {
        return;
    }

    __disable_irq();
    axis_request_pending    = axis_config_pending;
    requested_axis_config   = axis_config_request;
    axis_config_pending     = 0U;
    reinitialize_requested  = reinitialize_pending;
    reinitialize_pending    = 0U;
    error_clear_requested   = i2c_error_clear_pending;
    i2c_error_clear_pending = 0U;
    accum_clear_requested   = accum_clear_pending;
    accum_clear_pending     = 0U;
    motion_clear_requested  = motion_clear_pending;
    motion_clear_pending    = 0U;
    resolution_requested    = resolution_pending;
    resolution_pending      = 0U;
    requested_res           = resolution_request;
    __enable_irq();

    if (error_clear_requested != 0U) {
        mixo_ots_clear_i2c_error_count();
    }

    if (accum_clear_requested != 0U) {
        mixo_ots_clear_accum();
    }

    if (motion_clear_requested != 0U) {
        mixo_ots_clear_motion_delta();
    }

    if (axis_request_pending != 0U) {
        if ((sensor_initialized == 0U) || (reinitialize_requested != 0U)) {
            if ((reinitialize_requested == 0U) && (axis_config != requested_axis_config)) {
                mixo_ots_clear_motion_data();
            }
            axis_config = requested_axis_config;
        } else if (axis_config != requested_axis_config) {
            config_result = mixo_ots_apply_axis_config(requested_axis_config);
            if (config_result == MIXO_OTS_CONFIG_OK) {
                axis_config = requested_axis_config;
                mixo_ots_clear_motion_data();
            } else if (config_result == MIXO_OTS_CONFIG_STATE_UNKNOWN) {
                sensor_initialized = 0U;
                sensor_init_status = MIXO_OTS_INIT_FAILED;
                polling_active     = 0U;
                irq_pending        = 0U;
                mixo_ots_mot_exti_deinit();
                mixo_ots_clear_motion_data();
            }
        }
    }

    if ((resolution_requested != 0U) && (reinitialize_requested == 0U)) {
        if (sensor_initialized == 0U) {
            /* The sensor cannot be configured yet; say so instead of leaving
             * the previous status in place. */
            mixo_ots_data.res_status = MIXO_OTS_RES_STATUS_NOT_READY;
        } else if ((requested_res == mixo_ots_data.res_x) && (requested_res == mixo_ots_data.res_y)) {
            /* Already active: nothing to write, but the request succeeded. */
            mixo_ots_data.res_status = MIXO_OTS_RES_STATUS_OK;
        } else {
            resolution_result = mixo_ots_set_resolution(requested_res);
            if (resolution_result == MIXO_OTS_CONFIG_OK) {
                mixo_ots_data.res_x      = requested_res;
                mixo_ots_data.res_y      = requested_res;
                mixo_ots_data.res_status = MIXO_OTS_RES_STATUS_OK;
                mixo_ots_clear_motion_data();
            } else if (resolution_result == MIXO_OTS_CONFIG_FAILED) {
                mixo_ots_data.res_status = MIXO_OTS_RES_STATUS_ROLLBACK;
            } else {
                mixo_ots_data.res_status = MIXO_OTS_RES_STATUS_UNKNOWN;
                sensor_initialized       = 0U;
                sensor_init_status       = MIXO_OTS_INIT_FAILED;
                polling_active           = 0U;
                irq_pending              = 0U;
                mixo_ots_mot_exti_deinit();
                mixo_ots_clear_motion_data();
            }
        }
    }

    if (reinitialize_requested == 0U) {
        return;
    }

    sensor_init_status = MIXO_OTS_INITING;
    sensor_initialized = 0U;
    polling_active     = 0U;
    irq_pending        = 0U;
    idle_poll_count    = 0U;
    last_poll_ms       = 0U;
    mixo_ots_mot_exti_deinit();
    mixo_ots_clear_motion_data();
    initialized        = mixo_ots_try_init();
    sensor_initialized = initialized;
    sensor_init_status = (initialized != 0U) ? MIXO_OTS_INIT_SUCCESS : MIXO_OTS_INIT_FAILED;
}

bool mixo_hal_get_mot_level(void)
{
    return (HAL_GPIO_ReadPin(MOT_GPIO_Port, MOT_Pin) == GPIO_PIN_RESET) ? true : false;
}

void mixo_ots_mot_exti_init(void)
{
    __HAL_GPIO_EXTI_CLEAR_IT(MOT_Pin);
    EXTI->IMR1 |= MOT_Pin;
    HAL_NVIC_SetPriority(EXTI4_15_IRQn, 0U, 0U);
    HAL_NVIC_EnableIRQ(EXTI4_15_IRQn);
}

void mixo_ots_mot_exti_deinit(void)
{
    EXTI->IMR1 &= (uint32_t)(~MOT_Pin);
    __HAL_GPIO_EXTI_CLEAR_IT(MOT_Pin);
}

void mixo_ots_app_init(void)
{
    uint8_t retry;

    mixo_ots_mot_exti_deinit();
    mixo_ots_power_on();
    mixo_ots_set_slave_id(MIXO_OTS_I2C_ADDR_7BIT);

    polling_active                    = 0U;
    irq_pending                       = 0U;
    idle_poll_count                   = 0U;
    mixo_ots_data.ready_generation    = 0U;
    mixo_ots_data.dx_accum_generation = 0U;
    mixo_ots_data.dy_accum_generation = 0U;
    mixo_ots_data.dx_accum            = 0;
    mixo_ots_data.dy_accum            = 0;
    mixo_ots_overflow_flush();
    mixo_ots_data.res_x      = MIXO_OTS_RES_DEFAULT;
    mixo_ots_data.res_y      = MIXO_OTS_RES_DEFAULT;
    mixo_ots_data.res_status = MIXO_OTS_RES_STATUS_IDLE;
    mixo_ots_data.iqa        = 0U;
    mixo_ots_data.shutter    = 0U;
    mixo_ots_update_data(0, 0, 0U);

    sensor_initialized      = 0U;
    sensor_init_status      = MIXO_OTS_INITING;
    reinitialize_pending    = 0U;
    axis_config_pending     = 0U;
    i2c_error_clear_pending = 0U;
    accum_clear_pending     = 0U;
    motion_clear_pending    = 0U;
    resolution_pending      = 0U;
    resolution_request      = MIXO_OTS_RES_DEFAULT;
    last_env_ms             = 0U;
    axis_config             = MIXO_OTS_DEFAULT_AXIS_CONFIG;
    for (retry = 0U; retry < MIXO_OTS_INIT_RETRY_COUNT; retry++) {
        sensor_initialized = mixo_ots_try_init();
        if (sensor_initialized != 0U) {
            sensor_init_status = MIXO_OTS_INIT_SUCCESS;
            break;
        }
        if ((retry + 1U) < MIXO_OTS_INIT_RETRY_COUNT) {
            HAL_Delay(MIXO_OTS_INIT_RETRY_DELAY_MS);
        }
    }
    if (sensor_initialized == 0U) {
        sensor_init_status = MIXO_OTS_INIT_FAILED;
    }
}

uint8_t mixo_ots_get_init_status(void)
{
    return sensor_init_status;
}

void mixo_ots_request_reinitialize(void)
{
    reinitialize_pending = 1U;
    sensor_init_status   = MIXO_OTS_INITING;
}

uint8_t mixo_ots_get_axis_config(void)
{
    return axis_config;
}

void mixo_ots_request_axis_config(uint8_t config)
{
    if ((config & (uint8_t)~0x07U) == 0U) {
        axis_config_request = config;
        axis_config_pending = 1U;
    }
}

uint8_t mixo_ots_app_get_i2c_error_count(void)
{
    return mixo_ots_get_i2c_error_count();
}

void mixo_ots_request_i2c_error_count_clear(void)
{
    i2c_error_clear_pending = 1U;
}

void mixo_ots_request_clear_accum(void)
{
    accum_clear_pending = 1U;
}

void mixo_ots_request_clear_motion(void)
{
    motion_clear_pending = 1U;
}

void mixo_ots_request_resolution(uint8_t res)
{
    /* RES_X/RES_Y are 6-bit fields; report the rejection instead of staying
     * silent, so the host can tell an out-of-range write from a stale status. */
    if ((res == 0U) || (res > 0x3FU)) {
        mixo_ots_data.res_status = MIXO_OTS_RES_STATUS_OVER_RANGE;
        return;
    }
    resolution_request = res;
    resolution_pending = 1U;
}

void mixo_ots_app_poll(void)
{
    uint32_t now        = mixo_hal_get_tick_ms();
    uint8_t mot_status  = 0U;
    raw_data_t raw_data = {0, 0};
    int ret;

    mixo_ots_pending_service();

    if (sensor_initialized == 0U) {
        return;
    }

    if ((now - last_env_ms) >= 100U) {
        uint8_t iqa     = 0U;
        uint8_t shutter = 0U;

        last_env_ms = now;
        if ((mixo_ots_get_iqa(&iqa) == 0) && (mixo_ots_get_shutter(&shutter) == 0)) {
            mixo_ots_data.iqa     = iqa;
            mixo_ots_data.shutter = shutter;
        }
    }

    if (irq_pending != 0U) {
        irq_pending = 0U;
        mixo_ots_start_polling();
    }

    if (polling_active == 0U) {
        return;
    }

    if ((now - last_poll_ms) < MIXO_OTS_POLL_PERIOD_MS) {
        return;
    }
    last_poll_ms = now;

    ret = mixo_ots_get_mot_status(&mot_status);
    if (ret != 0) {
        return;
    }

    if ((mot_status & MIXO_OTS_MOTION_FLAG) == MIXO_OTS_MOTION_FLAG) {
        idle_poll_count = 0U;
        ret             = mixo_ots_get_raw_data(&raw_data);
        if (ret == 0) {
            if ((mot_status & MIXO_OTS_OVERFLOW_MASK) != 0U) {
                mixo_ots_record_overflow(raw_data.dx, raw_data.dy);
            }
            /* Keep the sample even when an axis overflowed: the sensor already
             * clamps that axis to the 12-bit range, the other axis is exact. */
            mixo_ots_update_data(raw_data.dx, raw_data.dy, 1U);
        }
    } else {
        idle_poll_count++;
        if (idle_poll_count >= MIXO_OTS_IDLE_POLL_LIMIT) {
            if (mixo_ots_forced_clear_int() != 0) {
                return;
            }

            mixo_ots_mot_exti_init();
            if (mixo_hal_get_mot_level()) {
                mixo_ots_mot_exti_deinit();
                idle_poll_count = 0U;
                return;
            }

            polling_active = 0U;
        }
    }
}

void HAL_GPIO_EXTI_Falling_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin == MOT_Pin && mixo_hal_get_mot_level()) {
        mixo_ots_mot_exti_deinit();
        irq_pending = 1U;
    }
}
