// Copyright (c) 2021 by Rockchip Electronics Co., Ltd. All Rights Reserved.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

/*-------------------------------------------
                Includes
-------------------------------------------*/
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#define _BASETSD_H
#include "postprocess/postprocess.h"
#include "rknn_api.h"
#define STB_IMAGE_IMPLEMENTATION
#include "stb/stb_image.h"
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "stb/stb_image_resize.h"

#define PERF_WITH_POST 1
/*-------------------------------------------
                  Functions
-------------------------------------------*/

static void dump_tensor_attr(rknn_tensor_attr* attr)
{
  printf("  index=%d, name=%s, n_dims=%d, dims=[%d, %d, %d, %d], n_elems=%d, size=%d, fmt=%s, type=%s, qnt_type=%s, "
         "zp=%d, scale=%f\n",
         attr->index, attr->name, attr->n_dims, attr->dims[0], attr->dims[1], attr->dims[2], attr->dims[3],
         attr->n_elems, attr->size, get_format_string(attr->fmt), get_type_string(attr->type),
         get_qnt_type_string(attr->qnt_type), attr->zp, attr->scale);
}

double __get_us(struct timeval t) { return (t.tv_sec * 1000000 + t.tv_usec); }

static unsigned char* load_data(FILE* fp, size_t ofst, size_t sz)
{
  unsigned char* data;
  int            ret;

  data = NULL;

  if (NULL == fp) {
    return NULL;
  }

  ret = fseek(fp, ofst, SEEK_SET);
  if (ret != 0) {
    printf("blob seek failure.\n");
    return NULL;
  }

  data = (unsigned char*)malloc(sz);
  if (data == NULL) {
    printf("buffer malloc failure.\n");
    return NULL;
  }
  ret = fread(data, 1, sz, fp);
  return data;
}

static unsigned char* load_model(const char* filename, int* model_size)
{
  FILE*          fp;
  unsigned char* data;

  fp = fopen(filename, "rb");
  if (NULL == fp) {
    printf("Open file %s failed.\n", filename);
    return NULL;
  }

  fseek(fp, 0, SEEK_END);
  int size = ftell(fp);

  data = load_data(fp, 0, size);

  fclose(fp);

  *model_size = size;
  return data;
}

// static int saveFloat(const char* file_name, float* output, int element_size)
// {
//   FILE* fp;
//   fp = fopen(file_name, "w");
//   for (int i = 0; i < element_size; i++) {
//     fprintf(fp, "%.6f\n", output[i]);
//   }
//   fclose(fp);
//   return 0;
// }

static unsigned char* load_image(const char* image_path, int req_height, int req_width, int &img_height, int &img_width)
{
  int req_channel = 3;
  int channel = 0;

  printf("load_image enter\n");
  if (strstr(image_path, ".rgb")) {
    FILE* fp = fopen(image_path, "rb");
    if (NULL == fp) {
        printf("load_image: Open file %s failed\n", image_path);
        return NULL;
    }

    fseek(fp, 0, SEEK_END);
    int size = ftell(fp);
    unsigned char* image_data = (unsigned char*)malloc(size);
    if (image_data == NULL) {
        fclose(fp);
        printf("load_image: buffer malloc failure\n");
        return NULL;
    }
    fseek(fp, 0, SEEK_SET);
    fread(image_data, 1, size, fp);
    fclose(fp);
    
    printf("load_image success\n");
    return image_data;
  }

   printf("stbi_load\n");
  unsigned char* image_data = stbi_load(image_path, &img_width, &img_height, &channel, req_channel);
  if (image_data == NULL) {
    printf("load image failed!\n");
    return NULL;
  }

  printf("stbir_resize_uint8");
  if (img_width != req_width || img_height != req_height) {
    unsigned char* image_resized = (unsigned char*)STBI_MALLOC(req_width * req_height * req_channel);
    if (!image_resized) {
      printf("malloc image failed!\n");
      STBI_FREE(image_data);
      return NULL;
    }
    if (stbir_resize_uint8(image_data, img_width, img_height, 0, image_resized, req_width, req_height, 0, channel) != 1) {
      printf("resize image failed!\n");
      STBI_FREE(image_data);
      return NULL;
    }
    STBI_FREE(image_data);
    image_data = image_resized;
  }

  return image_data;
}

/*-------------------------------------------
                  Main Functions
-------------------------------------------*/
int main(int argc, char** argv)
{
  char*          model_name = NULL;
  rknn_context   ctx;
  const float    nms_threshold      = NMS_THRESH;
  const float    box_conf_threshold = BOX_THRESH;
  struct timeval start_time, stop_time;
  int            ret;
  int            test_count         = 50;
  int            test_proc          =  0;

  if (argc < 3) {
    printf("Usage: %s <rknn model> <jpg> [test_count] [test_proc]\n", argv[0]);
    return -1;
  }

  printf("post process config: box_conf_threshold = %.2f, nms_threshold = %.2f\n", box_conf_threshold, nms_threshold);

  model_name       = (char*)argv[1];
  const char* image_name = argv[2];
  if (argc > 3) {
    test_count      = atoi(argv[3]);
  }
  if (argc > 4) {
    test_proc      = atoi(argv[4]);
  }
  /* Create the neural network */
  printf("rknn_yolov5_demo Loading mode...\n");
  int            model_data_size = 0;
  unsigned char* model_data      = load_model(model_name, &model_data_size);
  ret                            = rknn_init(&ctx, model_data, model_data_size, RKNN_FLAG_COLLECT_PERF_MASK, NULL);
  if (ret < 0) {
    printf("rknn_init error ret=%d\n", ret);
    return -1;
  }

  //ret = rknn_set_core_mask(ctx, RKNN_NPU_CORE_0_1_2);
  //if (ret < 0) {
  //  printf("rknn_set_core_mask error ret=%d\n", ret);
  //  return -1;
  //}
  
  rknn_sdk_version version;
  ret = rknn_query(ctx, RKNN_QUERY_SDK_VERSION, &version, sizeof(rknn_sdk_version));
  if (ret < 0) {
    printf("rknn_init error ret=%d\n", ret);
    return -1;
  }
  printf("sdk version: %s driver version: %s\n", version.api_version, version.drv_version);

  rknn_input_output_num io_num;
  ret = rknn_query(ctx, RKNN_QUERY_IN_OUT_NUM, &io_num, sizeof(io_num));
  if (ret < 0) {
    printf("rknn_init error ret=%d\n", ret);
    return -1;
  }
  printf("model input num: %d, output num: %d\n", io_num.n_input, io_num.n_output);

  rknn_tensor_attr input_attrs[io_num.n_input];
  memset(input_attrs, 0, sizeof(input_attrs));
  for (unsigned int i = 0; i < io_num.n_input; i++) {
    input_attrs[i].index = i;
    ret                  = rknn_query(ctx, RKNN_QUERY_INPUT_ATTR, &(input_attrs[i]), sizeof(rknn_tensor_attr));
    if (ret < 0) {
      printf("rknn_init error ret=%d\n", ret);
      return -1;
    }
    dump_tensor_attr(&(input_attrs[i]));
  }

  rknn_tensor_attr output_attrs[io_num.n_output];
  memset(output_attrs, 0, sizeof(output_attrs));
  for (unsigned int i = 0; i < io_num.n_output; i++) {
    output_attrs[i].index = i;
    ret                   = rknn_query(ctx, RKNN_QUERY_OUTPUT_ATTR, &(output_attrs[i]), sizeof(rknn_tensor_attr));
    dump_tensor_attr(&(output_attrs[i]));
  }

  int channel = 3;
  int width   = 0, img_width = 0;
  int height  = 0, img_height = 0;
  if (input_attrs[0].fmt == RKNN_TENSOR_NCHW) {
    printf("model is NCHW input fmt\n");
    channel = input_attrs[0].dims[1];
    height  = input_attrs[0].dims[2];
    width   = input_attrs[0].dims[3];
  } else {
    printf("model is NHWC input fmt\n");
    height  = input_attrs[0].dims[1];
    width   = input_attrs[0].dims[2];
    channel = input_attrs[0].dims[3];
  }

  printf("model input height=%d, width=%d, channel=%d\n", height, width, channel);
  unsigned char*     input_data   = NULL;
  input_data = load_image(image_name, height, width, img_height, img_width);

  printf("load_image success image_name:%s\n", image_name);
  
  rknn_input inputs[1];
  memset(inputs, 0, sizeof(inputs));
  inputs[0].index        = 0;
  inputs[0].type         = RKNN_TENSOR_UINT8;
  inputs[0].size         = width * height * channel;
  inputs[0].fmt          = RKNN_TENSOR_NHWC;
  inputs[0].pass_through = 0;
  inputs[0].buf          = (void*)input_data;
  
  printf("rknn_inputs_set\n");
  gettimeofday(&start_time, NULL);
  rknn_inputs_set(ctx, io_num.n_input, inputs);

  rknn_output outputs[io_num.n_output];
  memset(outputs, 0, sizeof(outputs));
  for (unsigned int i = 0; i < io_num.n_output; i++) {
    outputs[i].want_float = 0;
  }
  
  printf("rknn_run\n");
  ret = rknn_run(ctx, NULL);
  printf("rknn_outputs_get\n");
  
  ret = rknn_outputs_get(ctx, io_num.n_output, outputs, NULL);
  // for (unsigned int i = 0; i < io_num.n_output; i++) {
  //   printf("Output %d size: %d\n", i, output_attrs[i].size);
  //   float* output_data = (float*)outputs[i].buf;
  //   int num_elements = output_attrs[i].size / sizeof(float); 
  //   for (int j = 0; j < num_elements && j < 20; j++) {
  //     printf("Output %d element %d: %f\n", i, j, output_data[j]);
  //   }
  // }
  // saveFloat("/data/output0.dat", (float*)outputs[0].buf, output_attrs[0].size % sizeof(float));
  // saveFloat("/data/output1.dat", (float*)outputs[1].buf, output_attrs[1].size % sizeof(float));
  // saveFloat("/data/output2.dat", (float*)outputs[2].buf, output_attrs[2].size % sizeof(float));
  gettimeofday(&stop_time, NULL);
  // printf("once run use %f ms\n", (__get_us(stop_time) - __get_us(start_time)) / 1000);
  rknn_perf_run perf_run;
  ret = rknn_query(ctx, RKNN_QUERY_PERF_RUN, &perf_run, sizeof(perf_run));
  printf("Run success,cost %ld us", perf_run.run_duration);
  
  // post process
  float scale_w = (float)width / img_width;
  float scale_h = (float)height / img_height;

  detect_result_group_t detect_result_group;
  std::vector<float>    out_scales;
  std::vector<int32_t>  out_zps;
  for (unsigned int i = 0; i < io_num.n_output; ++i) {
    out_scales.push_back(output_attrs[i].scale);
    out_zps.push_back(output_attrs[i].zp);
  }
  post_process((int8_t*)outputs[0].buf, (int8_t*)outputs[1].buf, (int8_t*)outputs[2].buf, height, width,
               box_conf_threshold, nms_threshold, scale_w, scale_h, out_zps, out_scales, &detect_result_group);

  // Draw Objects
  char text[256];
  for (int i = 0; i < detect_result_group.count; i++) {
    detect_result_t* det_result = &(detect_result_group.results[i]);
    sprintf(text, "%s %.1f%%", det_result->name, det_result->prop * 100);
    printf("%s @ (%d %d %d %d) %f\n", det_result->name, det_result->box.left, det_result->box.top,
           det_result->box.right, det_result->box.bottom, det_result->prop);
  }

  ret = rknn_outputs_release(ctx, io_num.n_output, outputs);

  // loop test
  struct timeval start_time1, stop_time1;
  gettimeofday(&start_time, NULL);
  for (int i = 0; i < test_count; ++i) {
    rknn_input inputs1[1];
    memset(inputs, 0, sizeof(inputs));
    inputs1[0].index        = 0;
    inputs1[0].type         = RKNN_TENSOR_UINT8;
    inputs1[0].size         = width * height * channel;
    inputs1[0].fmt          = RKNN_TENSOR_NHWC;
    inputs1[0].pass_through = 0;
    inputs1[0].buf          = (void*)input_data;
    gettimeofday(&start_time1, NULL);
    rknn_inputs_set(ctx, io_num.n_input, inputs1);
    printf("model SetInputs: rknn input index=%u size %d, type %d, format %d (0-NCHW,1-NHWC)",
            inputs1[i].index, inputs1[i].size, inputs1[i].type, inputs1[i].fmt);
    ret = rknn_run(ctx, NULL);
    ret = rknn_outputs_get(ctx, io_num.n_output, outputs, NULL);
    if (test_proc) {
      post_process((int8_t*)outputs[0].buf, (int8_t*)outputs[1].buf, (int8_t*)outputs[2].buf, height, width,
                 box_conf_threshold, nms_threshold, scale_w, scale_h, out_zps, out_scales, &detect_result_group);
    }
    ret = rknn_outputs_release(ctx, io_num.n_output, outputs);
    ret = rknn_query(ctx, RKNN_QUERY_PERF_RUN, &perf_run, sizeof(perf_run));
    gettimeofday(&stop_time1, NULL);
    printf("loop i = %d rknn_run %ldms, loop_run %fms\n", i, (perf_run.run_duration / 1000), (__get_us(stop_time1) - __get_us(start_time1)) / 1000.0 );
  }
  gettimeofday(&stop_time, NULL);
  printf("loop count = %d , average run  %f ms\n", test_count,
         (__get_us(stop_time) - __get_us(start_time)) / 1000.0 / test_count);


  deinitPostProcess();
  // release
  ret = rknn_destroy(ctx);

  if (model_data) {
    free(model_data);
  }
  if (input_data != nullptr) {
    free(input_data);
  }

  return 0;
}
