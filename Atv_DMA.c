#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/i2c.h"
#include "hardware/dma.h"
#include "lib/aht20.h"
#include "lib/ssd1306.h"
#include "lib/font.h"

#define I2C_PORT i2c0               // i2c0 pinos 0 e 1, i2c1 pinos 2 e 3
#define I2C_SDA 0                   // 0 ou 2
#define I2C_SCL 1                   // 1 ou 3
#define AHT20_ADDR 0x38             // Endereço do AHT20
#define NUM_BYTES 6                 

// Cria um buffer para armazenar os 6 bytes lidos do barramento
static uint8_t buffer_leitura[NUM_BYTES];
static int dma_chan;
static volatile bool leitura_concluida = false;

AHT20_Data data;
ssd1306_t ssd;

void dma_handler() {
    // Limpa a interrupção do canal DMA
    dma_hw->ints0 = 1u << dma_chan;

    // Reinicia a transferência DMA para o buffer
    leitura_concluida = true;
}

// Inicialização de pinos e periféricos
void setup() {

    stdio_init_all();
    sleep_ms(2000);

    // Inicializa o I2C0
    i2c_init(I2C_PORT, 400 * 1000);
    gpio_set_function(I2C_SDA, GPIO_FUNC_I2C);
    gpio_set_function(I2C_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(I2C_SDA);
    gpio_pull_up(I2C_SCL);

    // Solicita canal DMA disponível e configura
    dma_chan = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config(dma_chan);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8); 
    channel_config_set_read_increment(&c, false);          
    channel_config_set_write_increment(&c, true);          
    channel_config_set_dreq(&c, DREQ_I2C0_RX);  

    dma_channel_configure(
        dma_chan,
        &c,
        buffer_leitura,         // Destino
        &i2c0_hw->data_cmd,     // Fonte
        NUM_BYTES,              // Tamanho
        false                   // Não inicia ainda
    );

    // Habilita interrupção para que a transferência recomece
    dma_channel_set_irq0_enabled(dma_chan, true);
    irq_set_exclusive_handler(DMA_IRQ_0, dma_handler);
    irq_set_enabled(DMA_IRQ_0, true);

}

void trigger_aht20_read() {
    // Conjunto de valores para instrução de medição
    uint8_t measure_cmd[] = {0xAC, 0x33, 0x00};

    // CPU indica que o sensor deve começar a medir (procedimento normal da I2C, presente em atividades passadas também)
    i2c_write_blocking(I2C_PORT, AHT20_ADDR, measure_cmd, 3, false);
    sleep_ms(80);

    // O DMA é preparado para receber os dados e inseri-los no buffer de leitura
    leitura_concluida = false;
    dma_channel_transfer_to_buffer_now(dma_chan, buffer_leitura, NUM_BYTES);

    // O sensor é "notificado" de que uma leitura vai ocorrer
    i2c_write_blocking(I2C_PORT, AHT20_ADDR, NULL, 0, true);

    // A CPU gera o clock no barramento I2C e os dados obtidos são capturados pelo DMA em 6 bytes
    for (int i = 0; i < NUM_BYTES - 1; i++) {
        // O comando 0x0100 indica comando de leitura
        // O loop então faz a CPU gerar clock no SCL para que 1 byte seja lido e os dados sejam lançados no RX
        // Os dados são coletados pela DMA nesse caso, não pela CPU
        i2c0_hw->data_cmd = 0x0100; // Comando READ
    }

    i2c0_hw->data_cmd = 0x0100 | 0x0200; 

    // A CPU fica "bloqueada" enquanto o DMA realiza a leitura (enquanto a flag de leitura for falsa)
    while (!leitura_concluida) {
        tight_loop_contents();
    }

    // Os bits lidos pela DMA são tratados para que sejam separados em valores para umidade e para temperatura
    uint32_t hum = ((uint32_t)buffer_leitura[1] << 12) | ((uint32_t)buffer_leitura[2] << 4) | ((buffer_leitura[3] & 0xF0) >> 4);
    uint32_t temp = ((uint32_t)(buffer_leitura[3] & 0x0F) << 16) | ((uint32_t)buffer_leitura[4] << 8) | buffer_leitura[5];
        
    // Conversão final para valores percentuais para a umidade e Celsius para a temperatura
    float h_final = hum * 100.0 / 1048576.0;
    float t_final = (temp * 200.0 / 1048576.0) - 50.0;

    printf("Temp: %.2f C, Umid: %.2f %%\n", t_final, h_final);
}

int main() {
    setup();

    while (true)
    {
        // A função que realiza a leitura dos dados com DMA é chamada periodicamente
        trigger_aht20_read();
        sleep_ms(2000);
    }
}