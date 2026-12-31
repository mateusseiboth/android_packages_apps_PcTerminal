package org.lineageos.pcterminal.core

/**
 * The screen reader of the Linux apps follows Android's once (README, "Screen reader", #34): while TalkBack or another
 * screen reader is on and the person never set the switch, it is turned on, and the containers install Orca and
 * eSpeak NG at their next start. From then on only the person changes it.
 */
object LinuxScreenReader {
    /** The change to send, or null when the switch stays as it is. */
    fun buildFollowUpdate(isAndroidReaderOn: Boolean, hasChosen: Boolean, features: Features?): FeaturesUpdate? =
        FeaturesUpdate(isScreenReader = true).takeIf { isAndroidReaderOn && !hasChosen && features?.isScreenReader == false }

    /** Nothing left to follow: the person set the switch, or it is on already. */
    fun isSettled(hasChosen: Boolean, features: Features?): Boolean = hasChosen || features?.isScreenReader == true
}
