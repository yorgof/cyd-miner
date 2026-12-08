/*
 * DNS for the setup network: every name has this device's address. A phone
 * that joins asks for a page it knows, is sent to the setup page instead, and
 * takes that to mean it should show the page.
 */
#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "app.h"
#include "dns_answer.h"

static const char *TAG = "dns";

static uint32_t address; /* network byte order */

static void dns_task(void *arg)
{
    static uint8_t buf[512];
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY)};
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0 || bind(s, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        ESP_LOGE(TAG, "no socket: phones will not be shown the setup page by themselves");
        vTaskDelete(NULL);
    }
    for (;;) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int n = recvfrom(s, buf, sizeof(buf), 0, (struct sockaddr *)&from, &from_len);
        if (n > 0 && (n = dns_answer(buf, n, sizeof(buf), address)) > 0) sendto(s, buf, n, 0, (struct sockaddr *)&from, from_len);
    }
}

void dns_start(uint32_t ip)
{
    address = ip;
    xTaskCreatePinnedToCore(dns_task, "dns", 3072, NULL, 4, NULL, 0);
}
