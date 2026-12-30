package com.hivemind.voice

import android.app.Activity
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.BaseAdapter
import android.widget.ListView
import android.widget.TextView

/**
 * Per-agent voice picker (long-press an agent card to open).
 *
 *   single tap → sample the voice ("Hi, I'm PA — this is my voice.")
 *   long-press → select it for that agent (Prefs; applied in sessions)
 *
 * Lists only the English voices included in the Kokoro model.
 */
class VoicePickerActivity : Activity() {

    companion object {
        const val EXTRA_AGENT_ID = "agent_id"
        const val EXTRA_AGENT_NAME = "agent_name"
    }

    private val ui = Handler(Looper.getMainLooper())
    private lateinit var tts: TtsEngine
    private lateinit var status: TextView
    private lateinit var list: ListView
    private var agentId = ""
    private var agentName = ""
    private var options: List<VoiceOption> = emptyList()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_voice_picker)

        agentId = intent.getStringExtra(EXTRA_AGENT_ID).orEmpty()
        agentName = intent.getStringExtra(EXTRA_AGENT_NAME).orEmpty()
        findViewById<TextView>(R.id.titleText).text = "Voice for $agentName"
        status = findViewById(R.id.statusText)
        list = findViewById(R.id.voiceList)

        status.text = "Loading Kokoro voices…"
        tts = TtsEngine(this, onQueueEmpty = {}, onError = { status.text = it },
            onReady = { populate() })
    }

    private data class VoiceOption(val name: String, val label: String)

    private fun populate() {
        options = KokoroTts.VOICES.map { v ->
            VoiceOption(v, v.split('_').joinToString(" ") { it.replaceFirstChar(Char::uppercase) })
        }
        list.adapter = VoiceAdapter()
        list.setOnItemClickListener { _, _, pos, _ ->
            if (pos in options.indices) sample(options[pos])
        }
        list.setOnItemLongClickListener { _, _, pos, _ ->
            if (pos in options.indices) select(options[pos])
            true
        }
        status.text = "${options.size} Kokoro voices — tap to sample, long-press to select"
    }

    private fun select(opt: VoiceOption) {
        android.util.Log.i("HivePicker", "SELECT ${opt.name} for $agentName")
        Prefs.setVoice(this, agentId, opt.name)
        status.text = "✓ ${opt.label} — voice set for $agentName"
        // Move the ✓ now — without a rebind the old row keeps showing the
        // checkmark and a successful selection LOOKS like it did nothing.
        (list.adapter as? android.widget.BaseAdapter)?.notifyDataSetChanged()
        ui.postDelayed({ finish() }, 900)
    }



    private fun sample(opt: VoiceOption) {
        tts.stop()
        tts.applyVoice(opt.name)
        status.text = "Sampling ${opt.label}…"
        tts.speakQueued("Hi, I'm $agentName — this is my voice.")
    }

    private inner class VoiceAdapter : BaseAdapter() {
        override fun getCount() = options.size
        override fun getItem(position: Int) = options[position]
        override fun getItemId(position: Int) = position.toLong()

        override fun getView(position: Int, convertView: View?, parent: ViewGroup): View {
            val v = convertView ?: LayoutInflater.from(this@VoicePickerActivity)
                .inflate(R.layout.voice_row, parent, false)
            val opt = options[position]
            v.findViewById<TextView>(R.id.voiceLabel).text = opt.label
            // Current selection marker.
            v.findViewById<TextView>(R.id.voiceCheck).visibility =
                if (opt.name == KokoroTts.resolveVoice(Prefs.voiceFor(this@VoicePickerActivity, agentId)))
                    View.VISIBLE else View.GONE
            return v
        }
    }

    override fun onDestroy() {
        ui.removeCallbacksAndMessages(null)
        tts.destroy()
        super.onDestroy()
    }
}
