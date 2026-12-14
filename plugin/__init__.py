from gettext import bindtextdomain, dgettext, gettext

from Components.Language import language
from Tools.Directories import SCOPE_PLUGINS, resolveFilename

PluginLanguageDomain = "DmxcsaMonitor"
PluginLanguagePath = "Extensions/DmxcsaMonitor/locale"


def localeInit():
	bindtextdomain(PluginLanguageDomain, resolveFilename(SCOPE_PLUGINS, PluginLanguagePath))


def _(text):
	translated = dgettext(PluginLanguageDomain, text)
	return gettext(text) if translated == text else translated


localeInit()
language.addCallback(localeInit)
