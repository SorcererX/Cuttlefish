#pragma once

#include <opencv2/core.hpp>

// dcraw's VNG (vng.cpp): a_raw16 16-bit, one channel; a_bgr16 16-bit BGR; a_pattern a BayerPattern's value.
void vngDcraw( const cv::Mat& a_raw16, cv::Mat& a_bgr16, int a_pattern );
