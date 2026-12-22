// libFuzzer target for evo-06-video's stun.c: any bytes as a STUN message to check.
#include <stdlib.h>
#include <string.h>
#include "../host/shim/psa_shim.c"
#include "../../cores3-lite/evo-06-video/main/stun.c"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static psa_key_id_t k;
    if (!k) {
        psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
        psa_set_key_type(&a, PSA_KEY_TYPE_HMAC);
        psa_set_key_bits(&a, 22 * 8);
        psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_MESSAGE | PSA_KEY_USAGE_VERIFY_MESSAGE);
        psa_set_key_algorithm(&a, PSA_ALG_HMAC(PSA_ALG_SHA_1));
        psa_import_key(&a, (const uint8_t *)"VOkJxbRl1RmTxUk/WvJxBt", 22, &k);
    }
    if (size > 2048)
        return 0;
    uint8_t *p = malloc(size ? size : 1);
    memcpy(p, data, size);
    stun_ok(p, (int)size, k);
    free(p);
    return 0;
}
