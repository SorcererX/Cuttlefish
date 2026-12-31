// Threshold-based variable number of gradients (VNG) demosaicking, ported from dcraw.c 9.28 (revision 1.478), whose
// notice says:
//
//   dcraw.c -- Dave Coffin's raw photo decoder
//   Copyright 1997-2018 by Dave Coffin, dcoffin a cybercom o net
//   [...] The functions that process Foveon images have been RESTRICTED since Revision 1.237. All other code remains
//   free for all uses.
//
// The functions used here (border_interpolate, lin_interpolate and vng_interpolate) are not RESTRICTED. The method is
// that of E. Chang, S. Cheung and D. Pan, "Color filter array recovery using a threshold-based variable number of
// gradients", Proc. SPIE 3650 (1999).
//
// The port keeps dcraw's integer arithmetic and tables, for Bayer patterns (period 2), with each pixel's four values
// in a row of 16-bit levels as dcraw has them. dcraw interpolates in place but writes each row only when the rows
// that read it are done, so every pixel is computed from the bilinear image; here that image is kept whole and the
// rows are computed in parallel.

#include "vngdcraw.h"

#include <opencv2/core/utility.hpp>

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace
{
    int clip( int a_x )
    {
        return std::min( 65535, std::max( 0, a_x ) );
    }

    struct Image
    {
        int width, height, pattern;
        std::vector< uint16_t > pixels; // 4 per pixel: red, green, blue and an unused one, as dcraw's image

        // The colour at a pixel, 0 red, 1 green and 2 blue (both greens are 1); rows and columns may be negative.
        int fcol( int a_row, int a_col ) const
        {
            static const int colours[ 4 ][ 4 ] = { { 0, 1, 1, 2 }, { 1, 0, 2, 1 }, { 1, 2, 0, 1 }, { 2, 1, 1, 0 } };
            return colours[ pattern ][ ( a_row & 1 ) * 2 + ( a_col & 1 ) ];
        }

        uint16_t* at( int a_row, int a_col )
        {
            return pixels.data() + ( size_t( a_row ) * width + a_col ) * 4;
        }
    };

    // dcraw's border_interpolate: the missing colours of the pixels within a_border of the edges, as the means of
    // the samples of each colour in the 3x3 around.
    void borderInterpolate( Image& a_image, int a_border )
    {
        const int width = a_image.width, height = a_image.height;
        for( int row = 0; row < height; row++ )
        {
            for( int col = 0; col < width; col++ )
            {
                if( col == a_border && row >= a_border && row < height - a_border )
                {
                    col = width - a_border;
                }

                unsigned sum[ 8 ] = {};
                for( int y = row - 1; y != row + 2; y++ )
                {
                    for( int x = col - 1; x != col + 2; x++ )
                    {
                        if( y >= 0 && x >= 0 && y < height && x < width )
                        {
                            const int f = a_image.fcol( y, x );
                            sum[ f ] += a_image.at( y, x )[ f ];
                            sum[ f + 4 ]++;
                        }
                    }
                }

                const int f = a_image.fcol( row, col );
                for( int c = 0; c < 3; c++ )
                {
                    if( c != f && sum[ c + 4 ] )
                    {
                        a_image.at( row, col )[ c ] = uint16_t( sum[ c ] / sum[ c + 4 ] );
                    }
                }
            }
        }
    }

    // dcraw's lin_interpolate: bilinear, from tables of the neighbours of each pixel of the pattern (the 3x3, the
    // nearer ones weighted more), in 8-bit fixed point.
    void linInterpolate( Image& a_image )
    {
        const int width = a_image.width, height = a_image.height, size = 2;
        int code[ 2 ][ 2 ][ 32 ];
        borderInterpolate( a_image, 1 );
        for( int row = 0; row < size; row++ )
        {
            for( int col = 0; col < size; col++ )
            {
                int* ip = code[ row ][ col ] + 1;
                const int f = a_image.fcol( row, col );
                int sum[ 4 ] = {};
                for( int y = -1; y <= 1; y++ )
                {
                    for( int x = -1; x <= 1; x++ )
                    {
                        const int shift = ( y == 0 ) + ( x == 0 );
                        const int color = a_image.fcol( row + y, col + x );
                        if( color == f )
                        {
                            continue;
                        }

                        *ip++ = ( width * y + x ) * 4 + color;
                        *ip++ = shift;
                        *ip++ = color;
                        sum[ color ] += 1 << shift;
                    }
                }

                code[ row ][ col ][ 0 ] = int( ip - code[ row ][ col ] ) / 3;
                for( int c = 0; c < 3; c++ )
                {
                    if( c != f )
                    {
                        *ip++ = c;
                        *ip++ = 256 / sum[ c ];
                    }
                }
            }
        }

        // Each pixel reads only the samples of its neighbours and writes only its missing colours: rows in parallel.
        cv::parallel_for_( cv::Range( 1, std::max( 1, height - 1 ) ), [ & ]( const cv::Range& a_rows )
        {
            for( int row = a_rows.start; row < a_rows.end; row++ )
            {
                for( int col = 1; col < width - 1; col++ )
                {
                    uint16_t* pix = a_image.at( row, col );
                    const int* ip = code[ row % size ][ col % size ];
                    int sum[ 4 ] = {};
                    for( int i = *ip++; i--; ip += 3 )
                    {
                        sum[ ip[ 2 ] ] += pix[ ip[ 0 ] ] << ip[ 1 ];
                    }

                    for( int i = 3; --i; ip += 2 )
                    {
                        pix[ ip[ 0 ] ] = uint16_t( sum[ ip[ 0 ] ] * ip[ 1 ] >> 8 );
                    }
                }
            }
        } );
    }
}

void vngDcraw( const cv::Mat& a_raw16, cv::Mat& a_bgr16, int a_pattern )
{
    CV_Assert( a_raw16.type() == CV_16UC1 );
    // dcraw's table of the gradients' terms: two pixels' offsets (rows, columns), a weight shift, and the gradients
    // (bits, numbered clockwise from NW=0 to W=7) that the difference of the two adds to.
    static const int terms[] = {
        -2, -2, +0, -1, 0, 0x01, -2, -2, +0, +0, 1, 0x01, -2, -1, -1, +0, 0, 0x01, -2, -1, +0, -1, 0, 0x02, -2, -1, +0, +0, 0, 0x03,
        -2, -1, +0, +1, 1, 0x01, -2, +0, +0, -1, 0, 0x06, -2, +0, +0, +0, 1, 0x02, -2, +0, +0, +1, 0, 0x03, -2, +1, -1, +0, 0, 0x04,
        -2, +1, +0, -1, 1, 0x04, -2, +1, +0, +0, 0, 0x06, -2, +1, +0, +1, 0, 0x02, -2, +2, +0, +0, 1, 0x04, -2, +2, +0, +1, 0, 0x04,
        -1, -2, -1, +0, 0, 0x80, -1, -2, +0, -1, 0, 0x01, -1, -2, +1, -1, 0, 0x01, -1, -2, +1, +0, 1, 0x01, -1, -1, -1, +1, 0, 0x88,
        -1, -1, +1, -2, 0, 0x40, -1, -1, +1, -1, 0, 0x22, -1, -1, +1, +0, 0, 0x33, -1, -1, +1, +1, 1, 0x11, -1, +0, -1, +2, 0, 0x08,
        -1, +0, +0, -1, 0, 0x44, -1, +0, +0, +1, 0, 0x11, -1, +0, +1, -2, 1, 0x40, -1, +0, +1, -1, 0, 0x66, -1, +0, +1, +0, 1, 0x22,
        -1, +0, +1, +1, 0, 0x33, -1, +0, +1, +2, 1, 0x10, -1, +1, +1, -1, 1, 0x44, -1, +1, +1, +0, 0, 0x66, -1, +1, +1, +1, 0, 0x22,
        -1, +1, +1, +2, 0, 0x10, -1, +2, +0, +1, 0, 0x04, -1, +2, +1, +0, 1, 0x04, -1, +2, +1, +1, 0, 0x04, +0, -2, +0, +0, 1, 0x80,
        +0, -1, +0, +1, 1, 0x88, +0, -1, +1, -2, 0, 0x40, +0, -1, +1, +0, 0, 0x11, +0, -1, +2, -2, 0, 0x40, +0, -1, +2, -1, 0, 0x20,
        +0, -1, +2, +0, 0, 0x30, +0, -1, +2, +1, 1, 0x10, +0, +0, +0, +2, 1, 0x08, +0, +0, +2, -2, 1, 0x40, +0, +0, +2, -1, 0, 0x60,
        +0, +0, +2, +0, 1, 0x20, +0, +0, +2, +1, 0, 0x30, +0, +0, +2, +2, 1, 0x10, +0, +1, +1, +0, 0, 0x44, +0, +1, +1, +2, 0, 0x10,
        +0, +1, +2, -1, 1, 0x40, +0, +1, +2, +0, 0, 0x60, +0, +1, +2, +1, 0, 0x20, +0, +1, +2, +2, 0, 0x10, +1, -2, +1, +0, 0, 0x80,
        +1, -1, +1, +1, 0, 0x88, +1, +0, +1, +2, 0, 0x08, +1, +0, +2, -1, 0, 0x40, +1, +0, +2, +1, 0, 0x10 };
    static const int chood[] = { -1, -1, -1, 0, -1, +1, 0, +1, +1, +1, +1, 0, +1, -1, 0, -1 };

    Image image{ a_raw16.cols, a_raw16.rows, a_pattern, {} };
    const int width = image.width, height = image.height;
    image.pixels.assign( size_t( width ) * height * 4, 0 );
    for( int row = 0; row < height; row++ )
    {
        const uint16_t* in = a_raw16.ptr< uint16_t >( row );
        for( int col = 0; col < width; col++ )
        {
            image.at( row, col )[ image.fcol( row, col ) ] = in[ col ];
        }
    }

    linInterpolate( image );

    // The tables of each pixel of the pattern: the terms whose two pixels have one colour (and are not the
    // pattern's diagonal neighbours of that colour), then for each of the 8 directions the offset of the neighbour,
    // and of the one beyond it when that has the centre's colour and the neighbour does not.
    const int prow = 2, pcol = 2;
    std::vector< int > codes( size_t( prow ) * pcol * 320 );
    int* code[ prow ][ pcol ];
    int* ip = codes.data();
    for( int row = 0; row < prow; row++ )
    {
        for( int col = 0; col < pcol; col++ )
        {
            code[ row ][ col ] = ip;
            const int* cp = terms;
            for( int t = 0; t < 64; t++ )
            {
                const int y1 = *cp++, x1 = *cp++;
                const int y2 = *cp++, x2 = *cp++;
                const int weight = *cp++;
                const int grads = *cp++;
                const int color = image.fcol( row + y1, col + x1 );
                if( image.fcol( row + y2, col + x2 ) != color )
                {
                    continue;
                }

                const int diag = ( image.fcol( row, col + 1 ) == color && image.fcol( row + 1, col ) == color ) ? 2 : 1;
                if( std::abs( y1 - y2 ) == diag && std::abs( x1 - x2 ) == diag )
                {
                    continue;
                }

                *ip++ = ( y1 * width + x1 ) * 4 + color;
                *ip++ = ( y2 * width + x2 ) * 4 + color;
                *ip++ = weight;
                for( int g = 0; g < 8; g++ )
                {
                    if( grads & 1 << g )
                    {
                        *ip++ = g;
                    }
                }

                *ip++ = -1;
            }

            *ip++ = INT_MAX;
            cp = chood;
            for( int g = 0; g < 8; g++ )
            {
                const int y = *cp++, x = *cp++;
                *ip++ = ( y * width + x ) * 4;
                const int color = image.fcol( row, col );
                if( image.fcol( row + y, col + x ) != color && image.fcol( row + y * 2, col + x * 2 ) == color )
                {
                    *ip++ = ( y * width + x ) * 8 + color;
                }
                else
                {
                    *ip++ = 0;
                }
            }
        }
    }

    a_bgr16.create( a_raw16.size(), CV_16UC3 );
    cv::Mat out = a_bgr16;
    const auto put = [ & ]( int a_row, int a_col, const uint16_t* a_rgb )
    {
        uint16_t* o = out.ptr< uint16_t >( a_row ) + 3 * a_col;
        o[ 0 ] = a_rgb[ 2 ];
        o[ 1 ] = a_rgb[ 1 ];
        o[ 2 ] = a_rgb[ 0 ];
    };

    // Within 2 of the edges: the bilinear values.
    for( int row = 0; row < height; row++ )
    {
        const bool edge = row < 2 || row >= height - 2;
        for( int col = 0; col < width; col++ )
        {
            if( edge || col < 2 || col >= width - 2 )
            {
                put( row, col, image.at( row, col ) );
            }
        }
    }

    cv::parallel_for_( cv::Range( 2, std::max( 2, height - 2 ) ), [ & ]( const cv::Range& a_rows )
    {
        for( int row = a_rows.start; row < a_rows.end; row++ )
        {
            for( int col = 2; col < width - 2; col++ )
            {
                uint16_t* pix = image.at( row, col );
                const int* ip = code[ row % prow ][ col % pcol ];
                int gval[ 8 ] = {};
                int g;
                while( ( g = ip[ 0 ] ) != INT_MAX ) // the gradients
                {
                    const int diff = std::abs( int( pix[ g ] ) - int( pix[ ip[ 1 ] ] ) ) << ip[ 2 ];
                    gval[ ip[ 3 ] ] += diff;
                    ip += 5;
                    if( ( g = ip[ -1 ] ) == -1 )
                    {
                        continue;
                    }

                    gval[ g ] += diff;
                    while( ( g = *ip++ ) != -1 )
                    {
                        gval[ g ] += diff;
                    }
                }

                ip++;
                int gmin = gval[ 0 ], gmax = gval[ 0 ]; // the threshold
                for( g = 1; g < 8; g++ )
                {
                    gmin = std::min( gmin, gval[ g ] );
                    gmax = std::max( gmax, gval[ g ] );
                }

                if( gmax == 0 )
                {
                    put( row, col, pix );
                    continue;
                }

                const int thold = gmin + ( gmax >> 1 );
                int sum[ 4 ] = {};
                const int color = image.fcol( row, col );
                int num = 0;
                for( g = 0; g < 8; g++, ip += 2 ) // the mean over the directions below the threshold
                {
                    if( gval[ g ] <= thold )
                    {
                        for( int c = 0; c < 3; c++ )
                        {
                            if( c == color && ip[ 1 ] )
                            {
                                sum[ c ] += ( pix[ c ] + pix[ ip[ 1 ] ] ) >> 1;
                            }
                            else
                            {
                                sum[ c ] += pix[ ip[ 0 ] + c ];
                            }
                        }

                        num++;
                    }
                }

                uint16_t rgb[ 3 ];
                for( int c = 0; c < 3; c++ )
                {
                    int t = pix[ color ];
                    if( c != color )
                    {
                        t += ( sum[ c ] - sum[ color ] ) / num;
                    }

                    rgb[ c ] = uint16_t( clip( t ) );
                }

                put( row, col, rgb );
            }
        }
    } );
}
