package studio.perl.freerange

import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.net.Socket
import java.security.KeyPairGenerator
import java.security.KeyStore
import java.security.Principal
import java.security.PrivateKey
import java.security.cert.X509Certificate
import java.security.spec.ECGenParameterSpec
import javax.net.ssl.SSLContext
import javax.net.ssl.X509ExtendedKeyManager

internal class Identity {
    private val alias = "freerange-lan-ecdsa-v1"
    private val store = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }

    init {
        if (!store.containsAlias(alias)) {
            KeyPairGenerator.getInstance(KeyProperties.KEY_ALGORITHM_EC, "AndroidKeyStore").apply {
                initialize(KeyGenParameterSpec.Builder(alias, KeyProperties.PURPOSE_SIGN)
                    .setAlgorithmParameterSpec(ECGenParameterSpec("secp256r1"))
                    .setDigests(KeyProperties.DIGEST_SHA256, KeyProperties.DIGEST_SHA384, KeyProperties.DIGEST_SHA512,
                        KeyProperties.DIGEST_NONE)
                    .build())
                generateKeyPair()
            }
        }
    }

    private val certificate = store.getCertificate(alias) as X509Certificate

    val tls: SSLContext = SSLContext.getInstance("TLS").apply {
        init(arrayOf(object : X509ExtendedKeyManager() {
            override fun getClientAliases(type: String?, issuers: Array<out Principal>?) = null
            override fun chooseClientAlias(types: Array<out String>?, issuers: Array<out Principal>?, socket: Socket?) = null
            override fun getServerAliases(type: String?, issuers: Array<out Principal>?) =
                if (type == "EC" || type == "ECDSA") arrayOf(alias) else null
            override fun chooseServerAlias(type: String?, issuers: Array<out Principal>?, socket: Socket?) =
                getServerAliases(type, issuers)?.first()
            override fun getPrivateKey(requested: String?): PrivateKey? =
                if (requested == alias) store.getKey(alias, null) as PrivateKey else null
            override fun getCertificateChain(requested: String?): Array<X509Certificate>? =
                if (requested == alias) arrayOf(certificate) else null
        }), null, null)
    }
}
