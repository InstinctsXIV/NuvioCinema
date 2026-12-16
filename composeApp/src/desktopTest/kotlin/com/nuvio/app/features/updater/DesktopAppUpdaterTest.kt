package com.nuvio.app.features.updater

import kotlinx.coroutines.runBlocking
import java.io.File
import java.nio.file.Files
import java.security.MessageDigest
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertTrue

class DesktopAppUpdaterTest {
    @Test
    fun releaseSourceTargetsNuvioCinemaGithubRepository() {
        assertEquals("InstinctsXIV", AppUpdaterPlatform.releaseSource.owner)
        assertEquals("NuvioCinema", AppUpdaterPlatform.releaseSource.repo)
        assertEquals("NuvioCinema", AppUpdaterPlatform.releaseSource.userAgent)
    }

    @Test
    fun verifyDownloadedUpdateChecksumAcceptsMatchingDigestAndRejectsMismatch() = runBlocking {
        val tempFile = Files.createTempFile("nuvio-updater-test-", ".msi").toFile()
        try {
            val payload = "nuvio-cinema-test-installer".encodeToByteArray()
            tempFile.writeBytes(payload)
            val expectedHex = MessageDigest.getInstance("SHA-256")
                .digest(payload)
                .joinToString("") { "%02x".format(it) }

            assertTrue(AppUpdaterPlatform.verifyDownloadedUpdateChecksum(tempFile.absolutePath, expectedHex))
            assertTrue(AppUpdaterPlatform.verifyDownloadedUpdateChecksum(tempFile.absolutePath, expectedHex.uppercase()))
            assertFalse(
                AppUpdaterPlatform.verifyDownloadedUpdateChecksum(
                    tempFile.absolutePath,
                    "0".repeat(64),
                ),
            )
        } finally {
            tempFile.delete()
        }
    }

    @Test
    fun windowsInstallerCommandLaunchesMsiExecWithSlashI() {
        val msi = File("NuvioCinema-Windows-x64-0.1.42-cinema.14.msi")
        val cmd = windowsInstallerCommand(msi)

        assertEquals(listOf("msiexec", "/i", msi.absolutePath), cmd)
    }
}
