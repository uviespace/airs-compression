/**
 * @file
 * @author Dominik Loidolt (dominik.loidolt@univie.ac.at)
 * @date   2025
 * @copyright GPL-2.0
 *
 * @brief Integer wavelet transform (IWT)
 */

#ifndef CMP_IWT_H
#define CMP_IWT_H

#include <stdint.h>

#include "../cmp.h"
#include "../common/sample_reader.h"


/**
 * @brief Performs a multi level integer wavelet transform (IWT) decomposition
 *
 * @param src_desc	source data descriptor pointer
 * @param output	output buffer for the decomposition coefficients, one
 *			int16_t per sample, at least 2-byte aligned
 */

void iwt_multi_level_i16(const struct sample_desc *src_desc, int16_t *output);


#endif /* CMP_IWT_H */
