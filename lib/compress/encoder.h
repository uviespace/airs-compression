/**
 * @file
 * @author Dominik Loidolt (dominik.loidolt@univie.ac.at)
 * @date   2025
 * @copyright GPL-2.0
 *
 * @brief Data Compression Encoder Header File
 */

#ifndef CMP_ENCODER_H
#define CMP_ENCODER_H

#include <stdint.h>
#include "../cmp.h"
#include "../common/bitstream_writer.h"


struct sample_desc;


/**
 * @brief Compression settings, the primary or the secondary settings of
 *	struct cmp_params
 */

struct cmp_setup {
	enum cmp_preprocessing preprocessing; /**< Preprocessing method */
	enum cmp_encoder_type encoder_type;   /**< Algorithm used for encoding samples */
	uint32_t encoder_param;               /**< Parameter of the encoder type */
	uint32_t outlier;                     /**< Outlier parameter (CMP_ENCODER_GOLOMB_MULTI) */
	uint32_t model_rate;                  /**< Model adaptation rate (MODEL only) */
};


/**
 * @brief Checks if the given encoder type and parameter are valid
 *
 * @param encoder_type	encoder type to check
 * @param encoder_param	parameter for the encoder
 * @param outlier	outlier parameter needed for CMP_ENCODER_GOLOMB_MULTI
 *
 * @returns an error code, which can be checked using cmp_is_error()
 */

uint32_t cmp_encoder_params_check(enum cmp_encoder_type encoder_type, uint32_t encoder_param,
				  uint32_t outlier);


/**
 * @brief Calculates the maximum worst cased compressed size
 *
 * @param num_samples	 number of data samples to compress
 *
 * @returns maximum possible compressed size in bytes, can be larger than the
 *	maximum values that can be stored in the compressed size header field
 */

uint64_t cmp_encoder_max_compressed_size(uint32_t num_samples);


/**
 * @brief Preprocesses and encodes the samples and flushes the bitstream
 *
 * @param s		non-NULL encoder setup. On success, s->outlier is the
 *			outlier that the encoder used.
 * @param src		non-NULL source data descriptor
 * @param work_buf	work buffer of the preprocessing (IWT, MODEL), large
 *			enough and at least 2-byte aligned. MODEL updates it in place.
 * @param bs		initialised bitstream writer
 *
 * @returns the size of the bitstream in bytes, or an error for invalid
 *	settings or a full destination, which can be checked with cmp_is_error()
 */

uint32_t cmp_encode(struct cmp_setup *s, const struct sample_desc *src, void *work_buf,
		    struct bitstream_writer *bs);

#endif /* CMP_ENCODER_H */
