// Residual interpolation demosaicking, ported from the Python reference code of IPOL article 358
// (https://www.ipol.im/pub/art/2021/358/), which comes with this notice:
//
// Copyright (c) 2021,  Qiyu Jin, Yu Guo, Gabriele Facciolo
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
// following conditions are met:
//
// * Redistributions of source code must retain the above copyright notice, this list of conditions and the following
//   disclaimer.
//
// * Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
//   following disclaimer in the documentation and/or other materials provided with the distribution.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
// INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
// DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
// SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
// WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
//
// Malvar-He-Cutler (at the end) is written from the paper: H. S. Malvar, L. He and R. Cutler, "High-quality linear
// interpolation for demosaicing of Bayer-patterned color images", ICASSP 2004. Its method is the subject of US patent
// 7,502,505 (Microsoft), whose adjusted expiry is 25 January 2027.
//
// The port computes what the reference does (on floats scaled so the white level is 255, with its filters, borders
// and constants), but in fused passes over tiles: a pixel's colour follows from its row and column, so there are no
// mask images, and each guided filter is one pass, a box sum of four channels, one pass and a box sum of two. A tile
// has a margin wide enough that it gives what the whole image would.

#include "demosaic.h"
#include "vngdcraw.h"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace
{
    // Tiles: TILE x TILE pixels with a margin as wide as an output pixel's value reaches into the mosaic (GBTF 11,
    // RI and MLRI 28 for red and blue), even so a tile keeps the pattern's phase. GBTF keeps whole planes per tile,
    // so its tiles are small enough to stay in the caches; RI and MLRI stream their guided filters, so theirs can be
    // larger, with less of each in the margin.
    struct Tiling
    {
        int tile, margin;
    };

    Tiling tiling( DemosaicMethod a_method )
    {
        return a_method == DemosaicMethod::Gbtf ? Tiling{ 128, 12 } : Tiling{ 128, 28 };
    }
    constexpr float sm_floor = 0.00001f * 255 * 255; // the guided filter's least variance
    constexpr float sm_middle = 128.0f;              // taken off RI's values before their products are summed

    inline int clampTo( int a_i, int a_n )
    {
        return a_i < 0 ? 0 : a_i >= a_n ? a_n - 1 : a_i;
    }

    inline float clip( float a_v )
    {
        return a_v < 0.0f ? 0.0f : a_v > 255.0f ? 255.0f : a_v;
    }

    // Where a tile's colours are: the parity of the rows and of the columns that have red (blue has the others).
    struct Layout
    {
        int redRow, redCol;
        bool green( int a_y, int a_x ) const { return ( ( a_y ^ a_x ^ redRow ^ redCol ) & 1 ) != 0; }
        bool red( int a_y, int a_x ) const { return ( a_y & 1 ) == redRow && ( a_x & 1 ) == redCol; }
        bool blue( int a_y, int a_x ) const { return ( a_y & 1 ) != redRow && ( a_x & 1 ) != redCol; }
    };

    Layout layout( BayerPattern a_pattern, int a_y0, int a_x0 )
    {
        // Red's row and column in the pattern's first 2x2, then as seen from the tile's corner.
        static const int sm_red[ 4 ][ 2 ] = { { 0, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 } };
        const int* red = sm_red[ int( a_pattern ) ];
        return { ( red[ 0 ] + a_y0 ) & 1, ( red[ 1 ] + a_x0 ) & 1 };
    }

    // How many of the rows (or columns) a window of radius a_r around each position covers inside 0..a_n-1: all of
    // them, and those of parity a_parity.
    void counts( int a_n, int a_r, int a_parity, std::vector< float >& a_all, std::vector< float >& a_sampled )
    {
        a_all.resize( a_n );
        a_sampled.resize( a_n );
        for( int i = 0; i < a_n; i++ )
        {
            const int lo = std::max( 0, i - a_r ), hi = std::min( a_n - 1, i + a_r );
            a_all[ i ] = float( hi - lo + 1 );
            // Those k in lo..hi with k & 1 == a_parity.
            const int first = ( lo & 1 ) == a_parity ? lo : lo + 1;
            a_sampled[ i ] = first > hi ? 0.0f : float( ( hi - first ) / 2 + 1 );
        }
    }

    enum class Laplacian
    {
        Row,   // [-1 0 2 0 -1] along the rows
        Column,
        Cross  // the 5x5 cross: 4 at the centre, -1 two pixels away in each direction
    };

    struct Scratch
    {
        // The last rows of the sample sums and of the coefficients, each channel a row of its own (4 and 2 per row).
        std::vector< float > sums, ab;
        std::vector< float > column, boxed, rowsAll, rowsSampled, colsAll, colsSampled, inverseCols;
    };

    // Across a_planes rows of a_w: each the sum over a window of radius a_h, zero past the ends (each row shifted by
    // every offset in the window, which vectorises).
    void sumAcross( const float* a_column, float* a_out, int a_w, int a_planes, int a_h )
    {
        for( int plane = 0; plane < a_planes; plane++ )
        {
            const float* in = a_column + size_t( plane ) * a_w;
            float* out = a_out + size_t( plane ) * a_w;
            std::fill( out, out + a_w, 0.0f );
            for( int k = -a_h; k <= a_h; k++ )
            {
                const int from = std::max( 0, -k ), to = std::min( a_w, a_w - k );
                for( int i = from; i < to; i++ )
                {
                    out[ i ] += in[ i + k ];
                }
            }
        }
    }

    // The guided filter of RI and MLRI (Algorithm 11 of the article, eps 0): the mosaic's samples at rows of parity
    // a_py and columns a_px fitted linearly to the guide a_I in windows of radius a_h across and a_v down, by their
    // values (RI) or by their Laplacians (MLRI); the clipped result is written into a_out where the row parity is
    // a_outRow and the column parity a_outCol (-1: any). It goes down the tile once, keeping only the last 2 a_v + 1
    // rows of its sums and coefficients (so they stay in the caches): row j's samples are summed, row j - a_v's
    // windows give its coefficients, and row j - 2 a_v's windows of those give its result.
    void guided( const cv::Mat& a_I, const cv::Mat& a_raw, int a_py, int a_px, int a_h, int a_v, DemosaicMethod a_method,
                 Laplacian a_laplacian, int a_outRow, int a_outCol, cv::Mat& a_out, Scratch& a_s )
    {
        const int w = a_raw.cols, h = a_raw.rows, ring = 2 * a_v + 1;
        a_s.sums.resize( size_t( ring ) * 4 * w );
        a_s.ab.resize( size_t( ring ) * 2 * w );
        a_s.column.resize( 4 * size_t( w ) );
        a_s.boxed.resize( 4 * size_t( w ) );
        a_s.inverseCols.resize( w );
        counts( h, a_v, a_py, a_s.rowsAll, a_s.rowsSampled );
        counts( w, a_h, a_px, a_s.colsAll, a_s.colsSampled );
        // 1 / the samples in each window, as a row and a column factor (1 where there are none: the sums are 0 then,
        // and so are the coefficients).
        for( int x = 0; x < w; x++ )
        {
            a_s.inverseCols[ x ] = a_s.colsSampled[ x ] == 0.0f ? 1.0f : 1.0f / a_s.colsSampled[ x ];
        }

        const auto sumsRow = [ & ]( int a_y ) { return &a_s.sums[ size_t( a_y % ring ) * 4 * w ]; };
        const auto abRow = [ & ]( int a_y ) { return &a_s.ab[ size_t( a_y % ring ) * 2 * w ]; };
        const auto sample = [ & ]( const cv::Mat& a_plane, int a_y, int a_x )
        {
            a_y = clampTo( a_y, h );
            a_x = clampTo( a_x, w );
            return ( a_y & 1 ) == a_py && ( a_x & 1 ) == a_px ? a_plane.at< float >( a_y, a_x ) : 0.0f;
        };

        // Per sampled pixel: guide, input, and the products of their values (RI) or of their Laplacians (MLRI).
        const bool ri = a_method == DemosaicMethod::Ri;
        const auto prepare = [ & ]( int y, float* a_row )
        {
            std::memset( a_row, 0, sizeof( float ) * 4 * w );
            float *s0 = a_row, *s1 = a_row + w, *s2 = a_row + 2 * w, *s3 = a_row + 3 * w;
            if( ri )
            {
                const float* I = a_I.ptr< float >( y );
                const float* p = a_raw.ptr< float >( y );
                // Less mid-grey: the variance and covariance are differences of means of products, which in float
                // keep more of their digits when the values are centred.
                for( int x = a_px; x < w; x += 2 )
                {
                    const float i = I[ x ] - sm_middle, q = p[ x ] - sm_middle;
                    s0[ x ] = i;
                    s1[ x ] = q;
                    s2[ x ] = i * q;
                    s3[ x ] = i * i;
                }

                return;
            }

            const float* I = a_I.ptr< float >( y );
            const float* p = a_raw.ptr< float >( y );
            // Away from the edges the Laplacian's taps, two pixels off, are samples too.
            const bool inner = y >= 2 && y < h - 2;
            const float *Iu = a_I.ptr< float >( clampTo( y - 2, h ) ), *Id = a_I.ptr< float >( clampTo( y + 2, h ) );
            const float *pu = a_raw.ptr< float >( clampTo( y - 2, h ) ), *pd = a_raw.ptr< float >( clampTo( y + 2, h ) );
            for( int x = a_px; x < w; x += 2 )
            {
                float lI, lp;
                if( inner && x >= 2 && x < w - 2 )
                {
                    switch( a_laplacian )
                    {
                        case Laplacian::Row:
                            lI = 2 * I[ x ] - I[ x - 2 ] - I[ x + 2 ];
                            lp = 2 * p[ x ] - p[ x - 2 ] - p[ x + 2 ];
                            break;
                        case Laplacian::Column:
                            lI = 2 * I[ x ] - Iu[ x ] - Id[ x ];
                            lp = 2 * p[ x ] - pu[ x ] - pd[ x ];
                            break;
                        default:
                            lI = 4 * I[ x ] - I[ x - 2 ] - I[ x + 2 ] - Iu[ x ] - Id[ x ];
                            lp = 4 * p[ x ] - p[ x - 2 ] - p[ x + 2 ] - pu[ x ] - pd[ x ];
                            break;
                    }

                    s0[ x ] = I[ x ];
                    s1[ x ] = p[ x ];
                    s2[ x ] = lI * lp;
                    s3[ x ] = lI * lI;
                    continue;
                }

                switch( a_laplacian )
                {
                    case Laplacian::Row:
                        lI = 2 * I[ x ] - sample( a_I, y, x - 2 ) - sample( a_I, y, x + 2 );
                        lp = 2 * p[ x ] - sample( a_raw, y, x - 2 ) - sample( a_raw, y, x + 2 );
                        break;
                    case Laplacian::Column:
                        lI = 2 * I[ x ] - sample( a_I, y - 2, x ) - sample( a_I, y + 2, x );
                        lp = 2 * p[ x ] - sample( a_raw, y - 2, x ) - sample( a_raw, y + 2, x );
                        break;
                    default:
                        lI = 4 * I[ x ] - sample( a_I, y, x - 2 ) - sample( a_I, y, x + 2 ) - sample( a_I, y - 2, x ) -
                             sample( a_I, y + 2, x );
                        lp = 4 * p[ x ] - sample( a_raw, y, x - 2 ) - sample( a_raw, y, x + 2 ) - sample( a_raw, y - 2, x ) -
                             sample( a_raw, y + 2, x );
                        break;
                }

                s0[ x ] = I[ x ];
                s1[ x ] = p[ x ];
                s2[ x ] = lI * lp;
                s3[ x ] = lI * lI;
            }
        };

        float* column = a_s.column.data();
        float* boxed = a_s.boxed.data();
        for( int j = 0; j < h + 2 * a_v; j++ )
        {
            // Only rows of the samples' parity hold any (the others are never read).
            if( j < h && ( j & 1 ) == a_py )
            {
                prepare( j, sumsRow( j ) );
            }

            // The coefficients per window, b = mean(p) - a mean(I) with a: for MLRI mean(lI lp) / max(mean(lI lI),
            // floor) (the means' common count n taken out of the ratio), for RI cov(I, p) / max(var(I), floor).
            const int y1 = j - a_v;
            if( y1 >= 0 && y1 < h )
            {
                std::fill( column, column + 4 * w, 0.0f );
                const int lo = std::max( 0, y1 - a_v ), hi = std::min( h - 1, y1 + a_v );
                for( int yy = ( lo & 1 ) == a_py ? lo : lo + 1; yy <= hi; yy += 2 )
                {
                    const float* row = sumsRow( yy );
                    for( int i = 0; i < 4 * w; i++ )
                    {
                        column[ i ] += row[ i ];
                    }
                }

                sumAcross( column, boxed, w, 4, a_h );
                const float inverseRows = a_s.rowsSampled[ y1 ] == 0.0f ? 1.0f : 1.0f / a_s.rowsSampled[ y1 ];
                const float* inverseCols = a_s.inverseCols.data();
                float *A = abRow( y1 ), *B = A + w;
                const float *sI = boxed, *sP = boxed + w, *sIp = boxed + 2 * w, *sII = boxed + 3 * w;
                if( ri )
                {
                    // Guide and input were summed less sm_middle (see prepare); b gets it back.
                    for( int x = 0; x < w; x++ )
                    {
                        const float inverse = inverseRows * inverseCols[ x ];
                        const float meanI = sI[ x ] * inverse, meanP = sP[ x ] * inverse;
                        const float a = ( sIp[ x ] * inverse - meanI * meanP ) / std::max( sII[ x ] * inverse - meanI * meanI, sm_floor );
                        A[ x ] = a;
                        B[ x ] = meanP - a * meanI + ( 1.0f - a ) * sm_middle;
                    }
                }
                else
                {
                    for( int x = 0; x < w; x++ )
                    {
                        const float inverse = inverseRows * inverseCols[ x ];
                        const float a = sIp[ x ] / std::max( sII[ x ], sm_floor / inverse );
                        A[ x ] = a;
                        B[ x ] = ( sP[ x ] - a * sI[ x ] ) * inverse;
                    }
                }
            }

            // The result, on the rows that are wanted: the mean coefficients over the window, applied to the guide.
            const int y2 = j - 2 * a_v;
            if( y2 >= 0 && y2 < h && ( a_outRow < 0 || ( y2 & 1 ) == a_outRow ) )
            {
                std::fill( column, column + 2 * w, 0.0f );
                const int lo = std::max( 0, y2 - a_v ), hi = std::min( h - 1, y2 + a_v );
                for( int yy = lo; yy <= hi; yy++ )
                {
                    const float* row = abRow( yy );
                    for( int i = 0; i < 2 * w; i++ )
                    {
                        column[ i ] += row[ i ];
                    }
                }

                sumAcross( column, boxed, w, 2, a_h );
                const float* I = a_I.ptr< float >( y2 );
                float* out = a_out.ptr< float >( y2 );
                const float rows = a_s.rowsAll[ y2 ];
                const float *A = boxed, *B = boxed + w;
                const int start = a_outCol >= 0 ? a_outCol : 0, step = a_outCol >= 0 ? 2 : 1;
                for( int x = start; x < w; x += step )
                {
                    const float n = rows * a_s.colsAll[ x ];
                    out[ x ] = clip( ( A[ x ] * I[ x ] + B[ x ] ) / n );
                }
            }
        }
    }

    // A tile's working planes.
    struct Planes
    {
        cv::Mat dh, dv, h2, v2, wh, wv, dif, green, red, blue, t1, t2, guideA, guideB;
        Scratch scratch;
    };

    // Green minus red/blue along the rows (a_dh) and down the columns (a_dv), each from interpolation in that
    // direction only: GBTF by Hamilton-Adams (Algorithm 3), RI and MLRI by guided filters (Algorithm 5).
    void differences( const cv::Mat& a_raw, const Layout& a_l, DemosaicMethod a_method, Planes& a_p )
    {
        const int w = a_raw.cols, h = a_raw.rows;
        for( cv::Mat* m : { &a_p.dh, &a_p.dv, &a_p.h2, &a_p.v2, &a_p.t1, &a_p.t2, &a_p.guideA, &a_p.guideB } )
        {
            m->create( h, w, CV_32F );
        }

        if( a_method == DemosaicMethod::Gbtf )
        {
            // [-1/4 1/2 1/2 1/2 -1/4] along each direction; green minus the rest is raw - that on green, that - raw
            // elsewhere.
            for( int y = 0; y < h; y++ )
            {
                const float* r = a_raw.ptr< float >( y );
                const float *up2 = a_raw.ptr< float >( clampTo( y - 2, h ) ), *up1 = a_raw.ptr< float >( clampTo( y - 1, h ) );
                const float *dn1 = a_raw.ptr< float >( clampTo( y + 1, h ) ), *dn2 = a_raw.ptr< float >( clampTo( y + 2, h ) );
                float *dh = a_p.dh.ptr< float >( y ), *dv = a_p.dv.ptr< float >( y );
                for( int x = 0; x < w; x++ )
                {
                    const float across = -0.25f * r[ clampTo( x - 2, w ) ] + 0.5f * ( r[ clampTo( x - 1, w ) ] + r[ x ] + r[ clampTo( x + 1, w ) ] ) -
                                         0.25f * r[ clampTo( x + 2, w ) ];
                    const float down = -0.25f * up2[ x ] + 0.5f * ( up1[ x ] + r[ x ] + dn1[ x ] ) - 0.25f * dn2[ x ];
                    const float sign = a_l.green( y, x ) ? -1.0f : 1.0f;
                    dh[ x ] = sign * ( across - r[ x ] );
                    dv[ x ] = sign * ( down - r[ x ] );
                }
            }

            // Their gradients, summed over three pixels across the direction.
            cv::Mat gh( h, w, CV_32F ), gv( h, w, CV_32F );
            for( int y = 0; y < h; y++ )
            {
                const float* dh = a_p.dh.ptr< float >( y );
                const float *up = a_p.dv.ptr< float >( clampTo( y - 1, h ) ), *dn = a_p.dv.ptr< float >( clampTo( y + 1, h ) );
                float *a = gh.ptr< float >( y ), *b = gv.ptr< float >( y );
                for( int x = 0; x < w; x++ )
                {
                    a[ x ] = std::fabs( dh[ clampTo( x - 1, w ) ] - dh[ clampTo( x + 1, w ) ] );
                    b[ x ] = std::fabs( up[ x ] - dn[ x ] );
                }
            }

            for( int y = 0; y < h; y++ )
            {
                const float *a0 = gh.ptr< float >( clampTo( y - 1, h ) ), *a1 = gh.ptr< float >( y ), *a2 = gh.ptr< float >( clampTo( y + 1, h ) );
                const float* b = gv.ptr< float >( y );
                float *h2 = a_p.h2.ptr< float >( y ), *v2 = a_p.v2.ptr< float >( y );
                for( int x = 0; x < w; x++ )
                {
                    h2[ x ] = a0[ x ] + a1[ x ] + a2[ x ];
                    v2[ x ] = b[ clampTo( x - 1, w ) ] + b[ x ] + b[ clampTo( x + 1, w ) ];
                }
            }

            return;
        }

        // RI and MLRI. Guides: along the rows, green's guide is green with red/blue averaged from the two beside it, and
        // red's/blue's is red/blue with green averaged beside it (each needed only on its own rows); down the
        // columns the same from above and below.
        cv::Mat& guideG = a_p.guideA;
        cv::Mat& guideC = a_p.guideB;
        for( int pass = 0; pass < 2; pass++ )
        {
            const bool rows = pass == 0;
            for( int y = 0; y < h; y++ )
            {
                const float* r = a_raw.ptr< float >( y );
                const float *up = a_raw.ptr< float >( clampTo( y - 1, h ) ), *dn = a_raw.ptr< float >( clampTo( y + 1, h ) );
                float *g = guideG.ptr< float >( y ), *c = guideC.ptr< float >( y );
                for( int x = 0; x < w; x++ )
                {
                    const float average = rows ? 0.5f * ( r[ clampTo( x - 1, w ) ] + r[ clampTo( x + 1, w ) ] ) : 0.5f * ( up[ x ] + dn[ x ] );
                    const bool green = a_l.green( y, x );
                    g[ x ] = green ? r[ x ] : average;
                    c[ x ] = green ? average : r[ x ];
                }
            }

            // Tentative values: t1 red/blue, t2 green. Along the rows red's rows need red and the green between
            // the reds, blue's rows blue and theirs; down the columns likewise by column.
            const int redRow = a_l.redRow, redCol = a_l.redCol, blueRow = 1 - redRow, blueCol = 1 - redCol;
            // Windows: RI's 11 pixels along the direction only, MLRI's 7x7.
            const Laplacian lap = rows ? Laplacian::Row : Laplacian::Column;
            const bool ri = a_method == DemosaicMethod::Ri;
            const int along = ri ? 5 : 3, across = ri ? 0 : 3;
            const int rh = rows ? along : across, rv = rows ? across : along;
            if( rows )
            {
                guided( guideG, a_raw, redRow, redCol, rh, rv, a_method, lap, redRow, -1, a_p.t1, a_p.scratch );
                guided( guideG, a_raw, blueRow, blueCol, rh, rv, a_method, lap, blueRow, -1, a_p.t1, a_p.scratch );
                guided( guideC, a_raw, redRow, blueCol, rh, rv, a_method, lap, redRow, -1, a_p.t2, a_p.scratch );
                guided( guideC, a_raw, blueRow, redCol, rh, rv, a_method, lap, blueRow, -1, a_p.t2, a_p.scratch );
            }
            else
            {
                guided( guideG, a_raw, redRow, redCol, rh, rv, a_method, lap, -1, redCol, a_p.t1, a_p.scratch );
                guided( guideG, a_raw, blueRow, blueCol, rh, rv, a_method, lap, -1, blueCol, a_p.t1, a_p.scratch );
                guided( guideC, a_raw, blueRow, redCol, rh, rv, a_method, lap, -1, redCol, a_p.t2, a_p.scratch );
                guided( guideC, a_raw, redRow, blueCol, rh, rv, a_method, lap, -1, blueCol, a_p.t2, a_p.scratch );
            }

            // Each missing colour: its tentative value plus the residual (known minus tentative) of the two
            // neighbours along the direction that have it; then green minus red/blue.
            cv::Mat& d = rows ? a_p.dh : a_p.dv;
            for( int y = 0; y < h; y++ )
            {
                const float* r = a_raw.ptr< float >( y );
                const float* t1 = a_p.t1.ptr< float >( y );
                const float* t2 = a_p.t2.ptr< float >( y );
                // The neighbours above and below (none past the edge: the reference's replicated border gives the
                // pixel itself there, which lacks the colour).
                const float *ru = y > 0 ? a_raw.ptr< float >( y - 1 ) : nullptr, *rd = y < h - 1 ? a_raw.ptr< float >( y + 1 ) : nullptr;
                const float *t1u = y > 0 ? a_p.t1.ptr< float >( y - 1 ) : nullptr, *t1d = y < h - 1 ? a_p.t1.ptr< float >( y + 1 ) : nullptr;
                const float *t2u = y > 0 ? a_p.t2.ptr< float >( y - 1 ) : nullptr, *t2d = y < h - 1 ? a_p.t2.ptr< float >( y + 1 ) : nullptr;
                float* out = d.ptr< float >( y );
                for( int x = 0; x < w; x++ )
                {
                    const bool green = a_l.green( y, x );
                    float residual = 0.0f;
                    if( rows )
                    {
                        const float* t = green ? t1 : t2;
                        residual = ( x > 0 ? r[ x - 1 ] - t[ x - 1 ] : 0.0f ) + ( x < w - 1 ? r[ x + 1 ] - t[ x + 1 ] : 0.0f );
                    }
                    else
                    {
                        const float *tu = green ? t1u : t2u, *td = green ? t1d : t2d;
                        residual = ( ru ? ru[ x ] - tu[ x ] : 0.0f ) + ( rd ? rd[ x ] - td[ x ] : 0.0f );
                    }

                    const float estimate = clip( ( green ? t1[ x ] : t2[ x ] ) + 0.5f * residual );
                    out[ x ] = green ? r[ x ] - estimate : estimate - r[ x ];
                }
            }
        }

        // The differences' gradients.
        for( int y = 0; y < h; y++ )
        {
            const float* dh = a_p.dh.ptr< float >( y );
            const float *up = a_p.dv.ptr< float >( clampTo( y - 1, h ) ), *dn = a_p.dv.ptr< float >( clampTo( y + 1, h ) );
            float *h2 = a_p.h2.ptr< float >( y ), *v2 = a_p.v2.ptr< float >( y );
            for( int x = 0; x < w; x++ )
            {
                h2[ x ] = std::fabs( dh[ clampTo( x - 1, w ) ] - dh[ clampTo( x + 1, w ) ] );
                v2[ x ] = std::fabs( up[ x ] - dn[ x ] );
            }
        }
    }

    // The green plane (the rest of Algorithms 3 and 5): the directional differences smoothed towards each side and
    // weighted by how little they vary there; a_p.dif keeps the combined difference for GBTF's red and blue.
    void green( const cv::Mat& a_raw, const Layout& a_l, DemosaicMethod a_method, Planes& a_p )
    {
        const int w = a_raw.cols, h = a_raw.rows;
        differences( a_raw, a_l, a_method, a_p );

        // How much the differences vary nearby (GBTF: a 5x5 Gaussian, RI: a 5x5 sum, MLRI: a 3x3 sum), and how far
        // to the side that is looked up (RI: two pixels, else one).
        if( a_method == DemosaicMethod::Gbtf )
        {
            const cv::Mat g = cv::getGaussianKernel( 5, 2.0, CV_32F );
            cv::sepFilter2D( a_p.h2, a_p.wh, CV_32F, g, g, cv::Point( -1, -1 ), 0, cv::BORDER_REPLICATE );
            cv::sepFilter2D( a_p.v2, a_p.wv, CV_32F, g, g, cv::Point( -1, -1 ), 0, cv::BORDER_REPLICATE );
        }
        else
        {
            const int size = a_method == DemosaicMethod::Ri ? 5 : 3;
            cv::boxFilter( a_p.h2, a_p.wh, CV_32F, cv::Size( size, size ), cv::Point( -1, -1 ), false, cv::BORDER_REPLICATE );
            cv::boxFilter( a_p.v2, a_p.wv, CV_32F, cv::Size( size, size ), cv::Point( -1, -1 ), false, cv::BORDER_REPLICATE );
        }

        const int off = a_method == DemosaicMethod::Ri ? 2 : 1;

        // One-sided smoothing over the pixel and the four beyond it.
        float side[ 5 ];
        if( a_method == DemosaicMethod::Gbtf )
        {
            const float k[ 5 ] = { 0.26f, 0.24f, 0.21f, 0.17f, 0.12f };
            std::copy( k, k + 5, side );
        }
        else
        {
            const cv::Mat g = cv::getGaussianKernel( 9, 1.0, CV_32F );
            float sum = 0;
            for( int i = 0; i < 5; i++ )
            {
                side[ i ] = g.at< float >( 4 + i );
                sum += side[ i ];
            }

            for( float& s : side )
            {
                s /= sum;
            }
        }

        a_p.dif.create( h, w, CV_32F );
        a_p.green.create( h, w, CV_32F );
        const auto weight = []( float a_v ) { return 1.0f / ( a_v * a_v + 1e-32f ); };
        for( int y = 0; y < h; y++ )
        {
            const float* r = a_raw.ptr< float >( y );
            const float* dh = a_p.dh.ptr< float >( y );
            const float* wh = a_p.wh.ptr< float >( y );
            const float *wvUp = a_p.wv.ptr< float >( clampTo( y - off, h ) ), *wvDn = a_p.wv.ptr< float >( clampTo( y + off, h ) );
            const float* dvRows[ 9 ];
            for( int k = 0; k < 9; k++ )
            {
                dvRows[ k ] = a_p.dv.ptr< float >( clampTo( y + k - 4, h ) );
            }

            float* dif = a_p.dif.ptr< float >( y );
            float* g = a_p.green.ptr< float >( y );
            for( int x = 0; x < w; x++ )
            {
                float n = 0, s = 0, e = 0, wst = 0;
                const bool inner = x >= 4 && x < w - 4;
                for( int k = 0; k < 5; k++ )
                {
                    n += side[ k ] * dvRows[ 4 - k ][ x ];
                    s += side[ k ] * dvRows[ 4 + k ][ x ];
                    e += side[ k ] * dh[ inner ? x + k : clampTo( x + k, w ) ];
                    wst += side[ k ] * dh[ inner ? x - k : clampTo( x - k, w ) ];
                }

                const float Wn = weight( wvUp[ x ] ), Ws = weight( wvDn[ x ] );
                const float Ww = weight( wh[ inner ? x - off : clampTo( x - off, w ) ] ), We = weight( wh[ inner ? x + off : clampTo( x + off, w ) ] );
                dif[ x ] = ( Wn * n + Ws * s + Ww * wst + We * e ) / ( Ww + We + Wn + Ws );
                g[ x ] = a_l.green( y, x ) ? r[ x ] : clip( dif[ x ] + r[ x ] );
            }
        }
    }

    // Red and blue from the green plane: GBTF by Algorithm 4, RI and MLRI by Algorithm 6.
    void redBlue( const cv::Mat& a_raw, const Layout& a_l, DemosaicMethod a_method, Planes& a_p )
    {
        const int w = a_raw.cols, h = a_raw.rows;
        a_p.red.create( h, w, CV_32F );
        a_p.blue.create( h, w, CV_32F );
        if( a_method == DemosaicMethod::Gbtf )
        {
            // On blue (red) pixels red (blue) is green minus the difference filtered by Prb; on green pixels green
            // minus the difference of the four neighbours' green and red (blue).
            const cv::Mat prb = ( cv::Mat_< float >( 7, 7 ) << 0, 0, -1, 0, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 10, 0, 10, 0, -1, 0, 0,
                                  0, 0, 0, 0, 0, -1, 0, 10, 0, 10, 0, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, -1, 0, 0 ) /
                                32.0f;
            cv::Mat filtered;
            cv::filter2D( a_p.dif, filtered, CV_32F, prb, cv::Point( -1, -1 ), 0, cv::BORDER_REPLICATE );
            cv::Mat& c = a_p.t1;
            c.create( h, w, CV_32F );
            for( int colour = 0; colour < 2; colour++ )
            {
                cv::Mat& out = colour == 0 ? a_p.red : a_p.blue;
                for( int y = 0; y < h; y++ )
                {
                    const float *r = a_raw.ptr< float >( y ), *g = a_p.green.ptr< float >( y ), *f = filtered.ptr< float >( y );
                    float* o = c.ptr< float >( y );
                    for( int x = 0; x < w; x++ )
                    {
                        const bool own = colour == 0 ? a_l.red( y, x ) : a_l.blue( y, x );
                        const bool other = colour == 0 ? a_l.blue( y, x ) : a_l.red( y, x );
                        o[ x ] = own ? r[ x ] : other ? g[ x ] - f[ x ] : 0.0f;
                    }
                }

                for( int y = 0; y < h; y++ )
                {
                    const float *r = a_raw.ptr< float >( y ), *o = c.ptr< float >( y );
                    const float *g = a_p.green.ptr< float >( y ), *gu = a_p.green.ptr< float >( clampTo( y - 1, h ) ),
                                *gd = a_p.green.ptr< float >( clampTo( y + 1, h ) );
                    const float *cu = c.ptr< float >( clampTo( y - 1, h ) ), *cd = c.ptr< float >( clampTo( y + 1, h ) );
                    float* out_ = out.ptr< float >( y );
                    for( int x = 0; x < w; x++ )
                    {
                        float v = o[ x ];
                        if( a_l.green( y, x ) )
                        {
                            const int l = clampTo( x - 1, w ), rr = clampTo( x + 1, w );
                            const float ag = 0.25f * ( gu[ x ] + gd[ x ] + g[ l ] + g[ rr ] );
                            const float ac = 0.25f * ( cu[ x ] + cd[ x ] + o[ l ] + o[ rr ] );
                            v += r[ x ] - ag + ac;
                        }

                        out_[ x ] = clip( v );
                    }
                }
            }

            return;
        }

        // RI and MLRI: the guided filter with green as guide over 11x11 windows, plus the bilinearly interpolated
        // residual.
        for( int colour = 0; colour < 2; colour++ )
        {
            const int py = colour == 0 ? a_l.redRow : 1 - a_l.redRow, px = colour == 0 ? a_l.redCol : 1 - a_l.redCol;
            cv::Mat& t = a_p.t1;
            guided( a_p.green, a_raw, py, px, 5, 5, a_method, Laplacian::Cross, -1, -1, t, a_p.scratch );
            cv::Mat& out = colour == 0 ? a_p.red : a_p.blue;
            // The residual on the samples, zero elsewhere, then the bilinear kernel ([1/2 1 1/2] down, then across;
            // replicated borders).
            cv::Mat& residual = a_p.t2;
            cv::Mat& down = a_p.dh;
            for( int y = 0; y < h; y++ )
            {
                const float *r = a_raw.ptr< float >( y ), *tr = t.ptr< float >( y );
                float* o = residual.ptr< float >( y );
                std::memset( o, 0, sizeof( float ) * w );
                if( ( y & 1 ) == py )
                {
                    for( int x = px; x < w; x += 2 )
                    {
                        o[ x ] = r[ x ] - tr[ x ];
                    }
                }
            }

            for( int y = 0; y < h; y++ )
            {
                const float *u = residual.ptr< float >( clampTo( y - 1, h ) ), *c = residual.ptr< float >( y ),
                            *d = residual.ptr< float >( clampTo( y + 1, h ) );
                float* o = down.ptr< float >( y );
                for( int x = 0; x < w; x++ )
                {
                    o[ x ] = c[ x ] + 0.5f * ( u[ x ] + d[ x ] );
                }
            }

            for( int y = 0; y < h; y++ )
            {
                const float *c = down.ptr< float >( y ), *tr = t.ptr< float >( y );
                float* o = out.ptr< float >( y );
                o[ 0 ] = clip( tr[ 0 ] + c[ 0 ] + 0.5f * ( c[ 0 ] + c[ std::min( 1, w - 1 ) ] ) );
                for( int x = 1; x < w - 1; x++ )
                {
                    o[ x ] = clip( tr[ x ] + c[ x ] + 0.5f * ( c[ x - 1 ] + c[ x + 1 ] ) );
                }

                if( w > 1 )
                {
                    o[ w - 1 ] = clip( tr[ w - 1 ] + c[ w - 1 ] + 0.5f * ( c[ w - 2 ] + c[ w - 1 ] ) );
                }
            }
        }
    }

    // Malvar-He-Cutler: each missing colour from a fixed 5x5 kernel, the bilinear estimate corrected by the
    // Laplacian of the colour that is there (the kernels' weights over 8; borders mirrored without repeating the edge).
    template< typename T >
    void malvarHeCutler( const cv::Mat& a_raw, cv::Mat& a_bgr, BayerPattern a_pattern )
    {
        const int w = a_raw.cols, h = a_raw.rows;
        const Layout l = layout( a_pattern, 0, 0 );
        // Column indices from -2 to w + 1, mirrored at the edges.
        std::vector< int > columns( w + 4 );
        for( int x = -2; x < w + 2; x++ )
        {
            columns[ x + 2 ] = cv::borderInterpolate( x, w, cv::BORDER_REFLECT_101 );
        }

        cv::parallel_for_( cv::Range( 0, h ),
                           [ & ]( const cv::Range& a_rows )
        {
            for( int y = a_rows.start; y < a_rows.end; y++ )
            {
                const T* r[ 5 ];
                for( int k = 0; k < 5; k++ )
                {
                    r[ k ] = a_raw.ptr< T >( cv::borderInterpolate( y + k - 2, h, cv::BORDER_REFLECT_101 ) );
                }

                T* out = a_bgr.ptr< T >( y );
                for( int x = 0; x < w; x++ )
                {
                    const int* c = &columns[ x + 2 ]; // c[ -2 ] .. c[ 2 ]
                    const float centre = r[ 2 ][ c[ 0 ] ];
                    const float n1 = r[ 1 ][ c[ 0 ] ], s1 = r[ 3 ][ c[ 0 ] ], w1 = r[ 2 ][ c[ -1 ] ], e1 = r[ 2 ][ c[ 1 ] ];
                    const float n2 = r[ 0 ][ c[ 0 ] ], s2 = r[ 4 ][ c[ 0 ] ], w2 = r[ 2 ][ c[ -2 ] ], e2 = r[ 2 ][ c[ 2 ] ];
                    const float diagonals = r[ 1 ][ c[ -1 ] ] + r[ 1 ][ c[ 1 ] ] + r[ 3 ][ c[ -1 ] ] + r[ 3 ][ c[ 1 ] ];
                    float red, green, blue;
                    if( l.green( y, x ) )
                    {
                        // The colour beside it in the row, and the one above and below it.
                        const float alongRow = ( 5 * centre + 4 * ( w1 + e1 ) - diagonals - ( w2 + e2 ) + 0.5f * ( n2 + s2 ) ) / 8;
                        const float alongColumn = ( 5 * centre + 4 * ( n1 + s1 ) - diagonals - ( n2 + s2 ) + 0.5f * ( w2 + e2 ) ) / 8;
                        const bool redRow = ( y & 1 ) == l.redRow;
                        green = centre;
                        red = redRow ? alongRow : alongColumn;
                        blue = redRow ? alongColumn : alongRow;
                    }
                    else
                    {
                        const float g = ( 4 * centre + 2 * ( n1 + s1 + w1 + e1 ) - ( n2 + s2 + w2 + e2 ) ) / 8;
                        const float opposite = ( 6 * centre + 2 * diagonals - 1.5f * ( n2 + s2 + w2 + e2 ) ) / 8;
                        const bool red_ = l.red( y, x );
                        green = g;
                        red = red_ ? centre : opposite;
                        blue = red_ ? opposite : centre;
                    }

                    out[ 3 * x ] = cv::saturate_cast< T >( blue );
                    out[ 3 * x + 1 ] = cv::saturate_cast< T >( green );
                    out[ 3 * x + 2 ] = cv::saturate_cast< T >( red );
                }
            }
        } );
    }
}

void demosaic( const cv::Mat& a_raw, cv::Mat& a_bgr, BayerPattern a_pattern, DemosaicMethod a_method, double a_white )
{
    CV_Assert( a_raw.channels() == 1 && ( a_raw.depth() == CV_8U || a_raw.depth() == CV_16U ) );
    const double top = a_raw.depth() == CV_8U ? 255.0 : 65535.0;
    const double white = a_white > 0 ? a_white : top;
    const int depth = a_raw.depth();
    a_bgr.create( a_raw.size(), CV_MAKETYPE( depth, 3 ) );
    cv::Mat out = a_bgr;
    if( a_method == DemosaicMethod::Mhc )
    {
        if( depth == CV_8U )
        {
            malvarHeCutler< uint8_t >( a_raw, out, a_pattern );
        }
        else
        {
            malvarHeCutler< uint16_t >( a_raw, out, a_pattern );
        }

        return;
    }

    if( a_method == DemosaicMethod::Vng )
    {
        // dcraw works on 16-bit levels; 8-bit ones are scaled up and back.
        if( depth == CV_8U )
        {
            cv::Mat raw16, bgr16;
            a_raw.convertTo( raw16, CV_16U, 257.0 );
            vngDcraw( raw16, bgr16, int( a_pattern ) );
            bgr16.convertTo( out, CV_8U, 1.0 / 257 );
        }
        else
        {
            vngDcraw( a_raw, out, int( a_pattern ) );
        }

        return;
    }

    const Tiling t = tiling( a_method );
    const int size = t.tile, margin = t.margin;
    const int tilesX = ( a_raw.cols + size - 1 ) / size;
    const int tilesY = ( a_raw.rows + size - 1 ) / size;
    cv::parallel_for_( cv::Range( 0, tilesX * tilesY ),
                       [ & ]( const cv::Range& a_range )
    {
        Planes planes; // reused by the tiles of this stripe
        cv::Mat tile;
        for( int i = a_range.start; i < a_range.end; i++ )
        {
            const cv::Rect inner( ( i % tilesX ) * size, ( i / tilesX ) * size, size, size );
            const cv::Rect image( 0, 0, a_raw.cols, a_raw.rows );
            const cv::Rect core = inner & image;
            const cv::Rect outer =
                cv::Rect( core.x - margin, core.y - margin, core.width + 2 * margin, core.height + 2 * margin ) & image;
            a_raw( outer ).convertTo( tile, CV_32F, 255.0 / white );
            const Layout l = layout( a_pattern, outer.y, outer.x );
            green( tile, l, a_method, planes );
            redBlue( tile, l, a_method, planes );

            const float scale = float( white / 255.0 );
            for( int y = 0; y < core.height; y++ )
            {
                const int ty = core.y - outer.y + y, tx = core.x - outer.x;
                const float *b = planes.blue.ptr< float >( ty ) + tx, *g = planes.green.ptr< float >( ty ) + tx,
                            *r = planes.red.ptr< float >( ty ) + tx;
                if( depth == CV_8U )
                {
                    uint8_t* o = out.ptr< uint8_t >( core.y + y ) + 3 * core.x;
                    for( int x = 0; x < core.width; x++ )
                    {
                        o[ 3 * x ] = cv::saturate_cast< uint8_t >( b[ x ] * scale );
                        o[ 3 * x + 1 ] = cv::saturate_cast< uint8_t >( g[ x ] * scale );
                        o[ 3 * x + 2 ] = cv::saturate_cast< uint8_t >( r[ x ] * scale );
                    }
                }
                else
                {
                    uint16_t* o = out.ptr< uint16_t >( core.y + y ) + 3 * core.x;
                    for( int x = 0; x < core.width; x++ )
                    {
                        o[ 3 * x ] = cv::saturate_cast< uint16_t >( b[ x ] * scale );
                        o[ 3 * x + 1 ] = cv::saturate_cast< uint16_t >( g[ x ] * scale );
                        o[ 3 * x + 2 ] = cv::saturate_cast< uint16_t >( r[ x ] * scale );
                    }
                }
            }
        }
    } );
}
