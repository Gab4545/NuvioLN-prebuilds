package space.nuvio.nativelegacy

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class ChaveClaraTest {
    private val kid = "3c788870aa11bb22cc33dd44ee55ff66"
    private val key = "000102030405060708090a0b0c0d0e0f"
    private val kid2 = "8dfc8dae00000000000000000000beef"

    @Test fun hexPairsPlainAndEncoded() {
        val claro = ChaveClara.daUrl("http://h/d/master.m3u8?d=x&clearkey=$kid:$key,$kid2:$key&vk=1")
        assertEquals(2, claro.size)
        assertEquals(kid, ChaveClara.hex(claro[0].kid))
        assertEquals(key, ChaveClara.hex(claro[0].chave))
        assertEquals("3c788870,8dfc8dae", ChaveClara.kids(claro))
        val cod = ChaveClara.daUrl("http://h/d/master.m3u8?clearkey=$kid%3A$key%2C$kid2%3a$key")
        assertEquals(2, cod.size)
        assertEquals(kid2, ChaveClara.hex(cod[1].kid))
    }

    @Test fun base64UrlAndUuidDashes() {
        val p = ChaveClara.daUrl("http://h/a.m3u8?clearkey=PHiIcKoRuyLMM91E7lX_Zg:AAECAwQFBgcICQoLDA0ODw==")
        assertEquals(1, p.size)
        assertEquals(kid, ChaveClara.hex(p[0].kid))
        assertEquals(key, ChaveClara.hex(p[0].chave))
        val u = ChaveClara.daUrl("http://h/a.m3u8?clearkey=3c788870-aa11-bb22-cc33-dd44ee55ff66:$key")
        assertEquals(kid, ChaveClara.hex(u[0].kid))
    }

    @Test fun invalidAbsentAndDuplicate() {
        assertTrue(ChaveClara.daUrl(null).isEmpty())
        assertTrue(ChaveClara.daUrl("http://h/a.m3u8").isEmpty())
        assertTrue(ChaveClara.daUrl("http://h/a.m3u8?x=1&xclearkey=$kid:$key").isEmpty())
        assertTrue(ChaveClara.daUrl("http://h/a.m3u8?clearkey=abc:$key,$kid").isEmpty())
        val d = ChaveClara.daUrl("http://h/a.m3u8?clearkey=$kid:$key,zz:$key,$kid:$key#frag")
        assertEquals(1, d.size)
    }

    @Test fun licenseJwkSet() {
        val p = ChaveClara.daUrl("http://h/a.m3u8?clearkey=$kid:$key")
        assertEquals(
            "{\"keys\":[{\"kty\":\"oct\",\"kid\":\"PHiIcKoRuyLMM91E7lX_Zg\",\"k\":\"AAECAwQFBgcICQoLDA0ODw\"}],\"type\":\"temporary\"}",
            ChaveClara.licenca(p))
        assertEquals("AQID", ChaveClara.base64Url(byteArrayOf(1, 2, 3)))
        assertEquals("AQ", ChaveClara.base64Url(byteArrayOf(1)))
    }

    @Test fun addonPairsFromBehaviorHints() {
        val p = ChaveClara.dePares("$kid:$key;PHiIcKoRuyLMM91E7lX_Zg:$key, $kid2 : $key,bad:$key")
        assertEquals(2, p.size)
        assertEquals("3c788870,8dfc8dae", ChaveClara.kids(p))
        assertTrue(ChaveClara.dePares(null).isEmpty())
        assertTrue(ChaveClara.dePares("").isEmpty())
    }
}
