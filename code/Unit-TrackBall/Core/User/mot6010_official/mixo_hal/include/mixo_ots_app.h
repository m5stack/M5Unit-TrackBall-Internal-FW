#pragma once

#include <stdint.h>

#define MIXO_OTS_INIT_SUCCESS (0x00U)
#define MIXO_OTS_INIT_FAILED  (0x01U)
#define MIXO_OTS_INITING      (0x02U)

/* Overflow FIFO depth; a full queue overwrites the oldest entry. */
#define MIXO_OTS_OVERFLOW_FIFO_LEN   (16U)
#define MIXO_OTS_OVERFLOW_ENTRY_SIZE (4U)

/* Resolution apply status reported through register 0x57. */
#define MIXO_OTS_RES_STATUS_IDLE       (0x00U)
#define MIXO_OTS_RES_STATUS_OK         (0x01U)
#define MIXO_OTS_RES_STATUS_ROLLBACK   (0x02U)
#define MIXO_OTS_RES_STATUS_UNKNOWN    (0x03U)
#define MIXO_OTS_RES_STATUS_OVER_RANGE (0x04U)
#define MIXO_OTS_RES_STATUS_NOT_READY  (0x05U)

typedef struct {
    int16_t dx;
    int16_t dy;
    int32_t dx_accum;
    int32_t dy_accum;
    uint8_t ready;
    uint8_t ready_generation;
    uint32_t dx_accum_generation;
    uint32_t dy_accum_generation;
    uint8_t iqa;
    uint8_t shutter;
    uint8_t res_x;
    uint8_t res_y;
    uint8_t res_status;
} mixo_ots_data_t;

extern volatile mixo_ots_data_t mixo_ots_data;

void mixo_ots_app_init(void);
void mixo_ots_app_poll(void);
uint8_t mixo_ots_get_init_status(void);
void mixo_ots_request_reinitialize(void);
uint8_t mixo_ots_get_axis_config(void);
void mixo_ots_request_axis_config(uint8_t config);
uint8_t mixo_ots_app_get_i2c_error_count(void);
void mixo_ots_request_i2c_error_count_clear(void);
void mixo_ots_request_clear_accum(void);
void mixo_ots_request_clear_motion(void);
void mixo_ots_request_resolution(uint8_t res);

/**
 * @brief Number of overflow entries waiting to be read (0 ~ 16).
 */
uint8_t mixo_ots_overflow_count(void);

/**
 * @brief Copies up to @p n oldest entries into @p out as little-endian
 *        int16 DX/DY pairs without removing them.
 * @return Number of entries copied, truncated to the queued count.
 */
uint8_t mixo_ots_overflow_peek(uint8_t n, uint8_t *out);

/**
 * @brief Removes @p n oldest entries, truncated to the queued count.
 */
void mixo_ots_overflow_pop(uint8_t n);

/**
 * @brief Drops every queued entry.
 */
void mixo_ots_overflow_flush(void);
void mixo_ots_mot_exti_init(void);
void mixo_ots_mot_exti_deinit(void);
