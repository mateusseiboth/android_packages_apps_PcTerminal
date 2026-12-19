package org.lineageos.pcterminal.ui

import org.lineageos.pcterminal.InstallFailure
import org.lineageos.pcterminal.R
import org.lineageos.pcterminal.core.ContainerError

/** What each daemon error tells the person. */
val ERROR_TEXTS: Map<ContainerError, Int> = mapOf(
    ContainerError.UNREACHABLE to R.string.error_unreachable,
    ContainerError.START_FAILED to R.string.error_start,
    ContainerError.EXEC_FAILED to R.string.error_exec,
    ContainerError.RUNNING to R.string.error_running,
    ContainerError.EXISTS to R.string.error_exists,
    ContainerError.BAD_NAME to R.string.error_bad_name,
    ContainerError.NO_SPACE to R.string.install_failed_space,
    ContainerError.NOT_RUNNING to R.string.error_start,
    ContainerError.NO_DEVICE to R.string.error_no_device,
    ContainerError.BUSY to R.string.error_busy,
    ContainerError.SHARE_FAILED to R.string.error_share,
    ContainerError.UNMOUNT_FAILED to R.string.error_unmount,
    ContainerError.BAD_ARCHIVE to R.string.error_bad_archive,
    ContainerError.PROVISION_FAILED to R.string.error_provision,
    ContainerError.PROVISION_OFFLINE to R.string.error_provision_offline,
    ContainerError.PROVISION_KEYS to R.string.error_provision_keys,
    ContainerError.PROVISION_REFUSED to R.string.error_provision_refused,
)

fun findErrorText(error: ContainerError): Int = ERROR_TEXTS[error] ?: R.string.error_generic

val INSTALL_FAILURE_TEXTS: Map<InstallFailure, Int> = mapOf(
    InstallFailure.DOWNLOAD to R.string.install_failed_download,
    InstallFailure.CHECKSUM to R.string.install_failed_checksum,
    InstallFailure.SPACE to R.string.install_failed_space,
    InstallFailure.ARCHIVE to R.string.install_failed_archive,
    InstallFailure.EXISTS to R.string.error_exists,
    InstallFailure.UNREACHABLE to R.string.error_unreachable,
    InstallFailure.OTHER to R.string.error_generic,
)
