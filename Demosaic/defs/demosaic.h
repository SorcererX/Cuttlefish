#pragma once

#include <opencv2/core.hpp>

// Bayer demosaicking: by residual interpolation (GBTF, RI and MLRI), ported to C++ from the Python reference code of
// Q. Jin, Y. Guo, J.-M. Morel and G. Facciolo, "A Mathematical Analysis and Implementation of Residual Interpolation
// Demosaicking Algorithms", Image Processing On Line 11 (2021), https://doi.org/10.5201/ipol.2021.358, which is under
// the BSD 2-Clause licence (its notice is in demosaic.cpp); by the linear filters of Malvar, He and Cutler; and by
// VNG, ported from dcraw (free for all uses; its notice is in vng.cpp).

// The colours of a sensor's first two pixels in its first row, then in its second row.
enum class BayerPattern
{
    RGGB,
    GRBG,
    GBRG,
    BGGR
};

enum class DemosaicMethod
{
    Gbtf, // gradient-based threshold-free colour filter array interpolation (Pekkucuksen and Altunbasak)
    Ri,   // residual interpolation (Kiku et al.)
    Mlri, // minimised-Laplacian residual interpolation (Kiku et al.)
    Mhc,  // Malvar, He and Cutler's gradient-corrected linear interpolation: fast, keeps each colour's flux
    Vng   // threshold-based variable number of gradients (Chang, Cheung and Pan), dcraw's implementation
};

// a_raw: 8- or 16-bit, one channel. a_bgr: three channels, BGR, of a_raw's depth. a_white: the level that is full
// scale (the residual methods' thresholds are relative to it; MHC and VNG do not use it); 0: the depth's top (255 or
// 65535). Runs in parallel.
void demosaic( const cv::Mat& a_raw, cv::Mat& a_bgr, BayerPattern a_pattern, DemosaicMethod a_method, double a_white = 0 );
