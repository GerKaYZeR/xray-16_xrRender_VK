package app.stalker.callofpripyat

/**
 * Игровые активити для каждого процесса (:soc / :cs / :cop). Каждая знает свою игру сама, поэтому
 * режим движка и корень ресурсов не зависят от Intent и не могут быть подменены извне
 * (все три exported=false).
 */
class SocActivity : BaseGameActivity() {
    override val game: Game = Game.SOC
}

class CsActivity : BaseGameActivity() {
    override val game: Game = Game.CS
}

class CopActivity : BaseGameActivity() {
    override val game: Game = Game.COP
}
