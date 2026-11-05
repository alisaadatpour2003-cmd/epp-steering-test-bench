/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * File Name          : freertos.c
  * Description        : Code for freertos applications
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "FreeRTOS.h"
#include "task.h"
#include "main.h"
#include "cmsis_os2.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#if DEBUG_TCP_TEST
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include <string.h>
#endif

#include <stdio.h>
#include "asda_a2_task.h"
#include "a2_logger.h"
#include "lwip.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */
/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define DEBUG_TCP_TEST   0
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
/* USER CODE BEGIN Variables */

#if DEBUG_TCP_TEST
const osThreadAttr_t tcpServerTask_attributes = {
    .name = "tcpServer",
    .stack_size = 1024 * 4,
    .priority = osPriorityNormal,
};
#endif

/* Definitions for CANopen / ASDA task */
osThreadId_t canopenTaskHandle;

const osThreadAttr_t canopenTask_attributes = {
    .name = "canopenTask",
    .stack_size = 2048 * 4,
    .priority = osPriorityHigh,
};

/* USER CODE END Variables */
/* Definitions for defaultTask */
osThreadId_t defaultTaskHandle;

const osThreadAttr_t defaultTask_attributes = {
    .name = "defaultTask",
    .stack_size = 512 * 4,
    .priority = (osPriority_t) osPriorityNormal,
};


/* Private function prototypes -----------------------------------------------*/
/* USER CODE BEGIN FunctionPrototypes */
#if DEBUG_TCP_TEST
void TcpServerTask(void *argument);
#endif

/* USER CODE END FunctionPrototypes */

void StartDefaultTask(void *argument);

extern void MX_LWIP_Init(void);
void MX_FREERTOS_Init(void); /* (MISRA C 2004 rule 8.1) */

/* Hook prototypes */
void vApplicationStackOverflowHook(xTaskHandle xTask, char *pcTaskName);

/* USER CODE BEGIN 4 */
void vApplicationStackOverflowHook(xTaskHandle xTask, char *pcTaskName)
{
   (void)xTask;(void)pcTaskName;
   ASDA_A2_RequestStop();
   taskDISABLE_INTERRUPTS();
   for (;;) {} /* Stop corrupted execution; external safety/SYNC timeout applies. */
}



/* USER CODE END 4 */

/**
  * @brief  FreeRTOS initialization
  * @param  None
  * @retval None
  */
void MX_FREERTOS_Init(void) {
  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* USER CODE BEGIN RTOS_MUTEX */
  /* add mutexes, ... */
  /* USER CODE END RTOS_MUTEX */

  /* USER CODE BEGIN RTOS_SEMAPHORES */
  /* add semaphores, ... */
  /* USER CODE END RTOS_SEMAPHORES */

  /* USER CODE BEGIN RTOS_TIMERS */
  /* start timers, add new ones, ... */
  /* USER CODE END RTOS_TIMERS */

  /* USER CODE BEGIN RTOS_QUEUES */
  /* add queues, ... */
  /* USER CODE END RTOS_QUEUES */

  /* Create the thread(s) */
  /* creation of defaultTask */
	defaultTaskHandle = osThreadNew(
	        StartDefaultTask,
	        NULL,
	        &defaultTask_attributes);

  /* USER CODE BEGIN RTOS_THREADS */
	canopenTaskHandle = osThreadNew(
	        canopen_task,
	        NULL,
	        &canopenTask_attributes);
#if A2_LOG_ENABLED
    const osThreadAttr_t log_attr={.name="sdLogger",.stack_size=8192,.priority=osPriorityBelowNormal};
    const osThreadAttr_t live_attr={.name="udpLive",.stack_size=4096,.priority=osPriorityNormal};
    const osThreadAttr_t upload_attr={.name="tcpArchive",.stack_size=8192,.priority=osPriorityBelowNormal};
    if(!osThreadNew(A2_LoggerTask,NULL,&log_attr) || !osThreadNew(A2_LiveTask,NULL,&live_attr) ||
       !osThreadNew(A2_UploadTask,NULL,&upload_attr))Error_Handler();
#endif
  /* add threads, ... */
  /* USER CODE END RTOS_THREADS */

  /* USER CODE BEGIN RTOS_EVENTS */
  /* add events, ... */
  /* USER CODE END RTOS_EVENTS */

}

/* USER CODE BEGIN Header_StartDefaultTask */
/**
  * @brief  Function implementing the defaultTask thread.
  * @param  argument: Not used
  * @retval None
  */
/* USER CODE END Header_StartDefaultTask */
void StartDefaultTask(void *argument)
{
  /* init code for LWIP */
  MX_LWIP_Init();
  A2_LoggerNetworkReady();
  A2_NetworkPoll();
  /* USER CODE BEGIN StartDefaultTask */
  /* Infinite loop */
  for(;;)
  {
    A2_NetworkPoll();osDelay(500);
  }
  /* USER CODE END StartDefaultTask */
}

/* Private application code --------------------------------------------------*/
/* USER CODE BEGIN Application */

#if DEBUG_TCP_TEST

void TcpServerTask(void *argument)
{
    int server_fd;
    int client_fd;

    struct sockaddr_in server_addr;
    struct sockaddr_in client_addr;
    socklen_t client_len;

    char rx_buf[128];

    server_fd = socket(AF_INET, SOCK_STREAM, 0);

    if (server_fd < 0)
    {
        printf("TCP socket error\r\n");
        osThreadExit();
    }

    memset(&server_addr, 0, sizeof(server_addr));

    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(5000);

    if (bind(server_fd,
             (struct sockaddr *)&server_addr,
             sizeof(server_addr)) < 0)
    {
        printf("TCP bind error\r\n");
        closesocket(server_fd);
        osThreadExit();
    }

    if (listen(server_fd, 1) < 0)
    {
        printf("TCP listen error\r\n");
        closesocket(server_fd);
        osThreadExit();
    }

    printf("TCP server listening on port 5000\r\n");

    for (;;)
    {
        client_len = sizeof(client_addr);

        client_fd = accept(server_fd,
                           (struct sockaddr *)&client_addr,
                           &client_len);

        if (client_fd >= 0)
        {
            const char *hello = "Hello from STM32H743\r\n";

            send(client_fd,
                 hello,
                 strlen(hello),
                 0);

            for (;;)
            {
                int len = recv(client_fd,
                               rx_buf,
                               sizeof(rx_buf) - 1,
                               0);

                if (len <= 0)
                {
                    break;
                }

                rx_buf[len] = '\0';

                send(client_fd,
                     rx_buf,
                     len,
                     0);
            }

            closesocket(client_fd);
        }
    }
}

#endif


/* USER CODE END Application */

