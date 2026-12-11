using System;
// celeste-vita: a stub Steamworks.NET for the PS Vita port.
//
// WHY THIS EXISTS, and why it is not optional:
//
// Celeste.exe references Steamworks.NET, and its Main does this before doing
// anything else:
//
//     if (SteamAPI.RestartAppIfNecessary(SteamID)) return;
//     if (!SteamAPI.Init()) { ErrorLog.Write("Steam not found!"); ErrorLog.Open(); return; }
//
// So on a console with no Steam, the game exits from Main before creating a
// window unless something satisfies that check. Shipping the real Steamworks.NET
// does not help: its P/Invokes target libsteam_api, which does not exist for
// Vita, so Init would throw DllNotFoundException instead of returning false.
//
// This assembly therefore reports that Steam is present and quietly discards
// everything sent to it. Achievements and stats are Steam-side state that a
// console build has no business claiming to record, so the getters report
// "not achieved" / zero rather than inventing values, and the setters return
// true so the game's own bookkeeping proceeds normally.
//
// The API surface here is exactly what Celeste.exe references -- derived from
// its member references, not from guesswork:
//
//     AppId_t..ctor(uint)
//     SteamAPI.Init() -> bool
//     SteamAPI.RestartAppIfNecessary(AppId_t) -> bool
//     SteamAPI.RunCallbacks() -> void
//     SteamApps.GetCurrentGameLanguage() -> string
//     SteamUserStats.GetAchievement(string, out bool) -> bool
//     SteamUserStats.SetAchievement(string) -> bool
//     SteamUserStats.RequestCurrentStats() -> bool
//     SteamUserStats.RequestGlobalStats(int) -> SteamAPICall_t
//     SteamUserStats.GetStat(string, out int) -> bool
//     SteamUserStats.SetStat(string, int) -> bool
//     SteamUserStats.GetGlobalStat(string, out long) -> bool
//     SteamUserStats.StoreStats() -> bool
//
// The assembly version must stay 10.0.0.0 to match Celeste's reference.
//
// This file is celeste-vita's own code (MIT). It is not derived from
// Steamworks.NET.

using System.Reflection;

[assembly: AssemblyTitle("Steamworks.NET")]
[assembly: AssemblyVersion("10.0.0.0")]
[assembly: AssemblyFileVersion("10.0.0.0")]

namespace Steamworks
{
	/// <summary>Steam application id. Only ever constructed by the game.</summary>
	public struct AppId_t
	{
		public uint m_AppId;

		public AppId_t(uint value)
		{
			m_AppId = value;
		}
	}

	/// <summary>Handle for an async Steam call. Never completes here.</summary>
	public struct SteamAPICall_t
	{
		public ulong m_SteamAPICall;

		public SteamAPICall_t(ulong value)
		{
			m_SteamAPICall = value;
		}
	}

	public static class SteamAPI
	{
		/// <summary>
		/// Reports success. Returning false would make Celeste's Main log
		/// "Steam not found!" and return without ever starting the game.
		/// </summary>
		public static bool Init()
		{
			// Deliberately noisy. This is the only managed code the port owns, so
			// it is the only place that can report from inside Celeste's Main --
			// and it doubles as the test of whether managed Console output
			// reaches the launcher log at all (it goes BCL -> SystemNative_Write
			// -> write(2) -> our _write, which is a different path from native
			// printf and had to be confirmed separately).
			Console.WriteLine("[stub] SteamAPI.Init reached; returning true");
			return true;
		}

		/// <summary>
		/// False means "no relaunch needed". True would make Main return
		/// immediately.
		/// </summary>
		public static bool RestartAppIfNecessary(AppId_t appId)
		{
			Console.WriteLine("[stub] RestartAppIfNecessary reached; returning false");
			return false;
		}

		/// <summary>Called every frame by Celeste. There is nothing to pump.</summary>
		public static void RunCallbacks()
		{
		}

		public static void Shutdown()
		{
		}
	}

	public static class SteamApps
	{
		/// <summary>
		/// Celeste uses this only to pick an initial language when no settings
		/// file exists yet, and its own --language flag overrides it. The Vita
		/// system language is not consulted here because the launcher does not
		/// currently pass it through; "english" is the same default Celeste
		/// falls back to.
		/// </summary>
		public static string GetCurrentGameLanguage()
		{
			return "english";
		}
	}

	public static class SteamUserStats
	{
		public static bool RequestCurrentStats()
		{
			return true;
		}

		public static SteamAPICall_t RequestGlobalStats(int historyDays)
		{
			// A handle that never completes: Celeste polls for the result and
			// simply does not display global stats, which is the honest outcome.
			return new SteamAPICall_t(0uL);
		}

		/// <summary>Always reports not-achieved: this build records nothing.</summary>
		public static bool GetAchievement(string name, out bool achieved)
		{
			achieved = false;
			return true;
		}

		public static bool SetAchievement(string name)
		{
			return true;
		}

		public static bool GetStat(string name, out int data)
		{
			data = 0;
			return true;
		}

		public static bool SetStat(string name, int data)
		{
			return true;
		}

		public static bool GetGlobalStat(string name, out long data)
		{
			data = 0L;
			return true;
		}

		public static bool StoreStats()
		{
			return true;
		}
	}
}
