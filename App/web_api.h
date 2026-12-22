#pragma once
#include "network.h"
#include "http_request.h"

int fanApi(const HttpRequest &request,FanController &fan,const ClimateSample &sample,
           bool connected,char *json,size_t size);
