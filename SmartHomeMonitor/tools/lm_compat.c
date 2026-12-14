/* lm_compat.c —— 兼容层：给 Debian 10 (glibc 2.28) 补齐 GLIBC_2.29 版本节点
 * 背景：sherpa-onnx 官方 armhf 包要求 libm 的 exp/log/log2/pow@GLIBC_2.29
 *       （glibc 2.29 给这几个 double 数学函数换了正确舍入实现，版本节点随之升）。
 * 做法：定义同名符号并挂 GLIBC_2.29 版本，内部用 dlsym(RTLD_NEXT) 转发给
 *       板上真实的 libm 2.28 实现，精度差别对本场景（KWS/ASR 特征）无影响。
 */
#define _GNU_SOURCE
#include <dlfcn.h>

typedef double (*fn1)(double);
typedef double (*fn2)(double, double);

static fn1 r_exp, r_log, r_log2;
static fn2 r_pow;

double exp(double x)   { if (!r_exp)  r_exp  = (fn1)dlsym(RTLD_NEXT, "exp");  return r_exp(x); }
double log(double x)   { if (!r_log)  r_log  = (fn1)dlsym(RTLD_NEXT, "log");  return r_log(x); }
double log2(double x)  { if (!r_log2) r_log2 = (fn1)dlsym(RTLD_NEXT, "log2"); return r_log2(x); }
double pow(double x, double y) { if (!r_pow) r_pow = (fn2)dlsym(RTLD_NEXT, "pow"); return r_pow(x, y); }
