#pragma once
#include <stdint.h>
typedef struct {int Lock,State;} I2C_HandleTypeDef;
typedef struct {int Mode,Pull,Speed,Alternate,Pin;} GPIO_InitTypeDef;
typedef int HAL_StatusTypeDef;
enum {HAL_OK,HAL_BUSY,HAL_ERROR,GPIO_PIN_RESET,GPIO_PIN_SET,GPIO_PIN_6,GPIO_PIN_7,GPIO_MODE_OUTPUT_OD,GPIO_PULLUP,GPIO_SPEED_FREQ_LOW,GPIO_SPEED_FREQ_HIGH,GPIO_MODE_AF_OD,GPIO_AF1_I2C1,HAL_UNLOCKED,HAL_I2C_STATE_RESET};
#define HAL_GPIO_Init(...)
#define HAL_GPIO_ReadPin(...) GPIO_PIN_SET
#define HAL_GPIO_WritePin(...)
#define __HAL_I2C_DISABLE(...)
#define __HAL_RCC_I2C1_FORCE_RESET()
#define __HAL_RCC_I2C1_RELEASE_RESET()
#define MX_I2C1_Init()
static unsigned ms,raw,temp,failT,failP;
#define HAL_GetTick() ms
#define HAL_I2C_Master_Transmit(...) HAL_OK
static int HAL_I2C_Master_Receive(I2C_HandleTypeDef*h,int addr,uint8_t*b,int n,int timeout){
 if((n==2&&failT)||(n==3&&failP))return HAL_ERROR;
 unsigned v=n==3?raw:n==2?temp:0;
 while(n){b[--n]=v;v>>=8;} return HAL_OK;
}
