#include "tasks/reset_button_task.h"

#include <stdio.h>

#include "driver/gpio.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mesh_reset.h"
#include "mesh_web.h"

static void onboard_rgb(rmt_channel_handle_t channel,rmt_encoder_handle_t encoder,uint8_t red,uint8_t green,uint8_t blue)
{
    if(!channel||!encoder)return;
    uint8_t grb[]={green,red,blue};rmt_transmit_config_t tx={.loop_count=0};
    if(rmt_transmit(channel,encoder,grb,sizeof(grb),&tx)==ESP_OK)(void)rmt_tx_wait_all_done(channel,100);
}

static void reset_button_task(void *unused)
{
    (void)unused;
    gpio_config_t button={.pin_bit_mask=1ULL<<GPIO_NUM_0,.mode=GPIO_MODE_INPUT,.pull_up_en=GPIO_PULLUP_ENABLE,.pull_down_en=GPIO_PULLDOWN_DISABLE,.intr_type=GPIO_INTR_DISABLE};
    if(gpio_config(&button)!=ESP_OK){vTaskDelete(NULL);return;}
    rmt_channel_handle_t led=NULL;rmt_encoder_handle_t encoder=NULL;
    const rmt_tx_channel_config_t channel_cfg={.gpio_num=GPIO_NUM_48,.clk_src=RMT_CLK_SRC_DEFAULT,.resolution_hz=10000000,.mem_block_symbols=64,.trans_queue_depth=1,.flags={.invert_out=0,.with_dma=0,.init_level=0}};
    const rmt_bytes_encoder_config_t encoder_cfg={.bit0={.level0=1,.duration0=4,.level1=0,.duration1=8},.bit1={.level0=1,.duration0=8,.level1=0,.duration1=4},.flags={.msb_first=1}};
    if(rmt_new_tx_channel(&channel_cfg,&led)==ESP_OK&&rmt_new_bytes_encoder(&encoder_cfg,&encoder)==ESP_OK)(void)rmt_enable(led);
    mesh_reset_t reset;mesh_reset_init(&reset);
    for(;;){
        /* Timing lives in mesh_reset_step so a bounce restarts the hold and the
         * 3 s/5 s thresholds cannot drift from the host-tested version. */
        mesh_reset_events_t ev=mesh_reset_step(&reset,gpio_get_level(GPIO_NUM_0)==0,
                                               (uint64_t)esp_timer_get_time());
        if(ev.presence)mesh_web_physical_presence();
        if(ev.led_changed){
            if(ev.led==MESH_RESET_LED_RED)onboard_rgb(led,encoder,255,0,0);
            else if(ev.led==MESH_RESET_LED_AMBER)onboard_rgb(led,encoder,255,100,0);
            else if(ev.led==MESH_RESET_LED_GREEN)onboard_rgb(led,encoder,0,255,0);
            else onboard_rgb(led,encoder,0,0,0);
        }
        if(ev.factory_reset&&mesh_web_factory_reset_physical()!=ESP_OK)
            printf("[RESET] Hardware factory reset could not start.\n");
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void reset_button_task_start(void)
{
    if (xTaskCreate(reset_button_task, "mesh_reset_button", 3072, NULL, 4, NULL) != pdPASS)
        printf("[WARN] Hardware factory-reset button monitor unavailable.\n");
}
