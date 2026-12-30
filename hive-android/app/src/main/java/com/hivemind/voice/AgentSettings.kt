package com.hivemind.voice

import android.app.Activity
import android.app.AlertDialog
import android.view.View
import android.widget.*
import android.text.Editable
import android.text.TextWatcher
import java.util.concurrent.Executor
import org.json.JSONArray
import org.json.JSONObject

private fun JSONArray?.strings(): List<String> =
    if (this == null) emptyList() else List(length()) { getString(it) }

fun editProfile(activity: Activity, api: ApiClient, io: Executor,
                agent: ApiClient.Agent, refresh: () -> Unit) = with(activity) {
    val form = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        val pad = (20 * resources.displayMetrics.density).toInt()
        setPadding(pad, pad / 2, pad, pad)
    }
    fun label(text: String) = form.addView(TextView(this).apply { this.text = text })
    fun choice(title: String, labels: List<String>, index: Int): Spinner {
        label(title)
        return Spinner(this).also {
            it.adapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item, labels)
            it.setSelection(index.coerceAtLeast(0))
            form.addView(it)
        }
    }
    val engines = CliEngine.values()
    val engine = choice("CLI", engines.map { it.label }, engines.indexOfFirst { it.id == agent.engine })
    var readProfile: () -> JSONObject = { JSONObject() }
    var selected = ""
    fun render() {
        val cli = engines[engine.selectedItemPosition]
        val key = cli.id
        if (selected == key) return
        selected = key
        form.removeViews(2, form.childCount - 2)
        val saved = if (key == agent.engine) agent.cli else JSONObject()
        val runtime = agent.cliStatus.optJSONObject("profile")?.optString("engine")
        if (key == agent.engine && agent.cliStatus.has("error_code"))
            label("CLI setup failed (" + agent.cliStatus.optString("error_code") + "). Check the worker.")
        val catalog = if (key == agent.engine && key == runtime) agent.cliStatus.optJSONArray("models") else null
        val models = mutableMapOf<String, List<String>>()
        for (i in 0 until (catalog?.length() ?: 0)) {
            val row = catalog!!.getJSONObject(i)
            models[row.getString("id")] = row.optJSONArray("levels").strings()
        }
        fun field(title: String, value: String) = AutoCompleteTextView(this).also { box ->
            label(title)
            box.hint = "CLI default"
            box.setSingleLine()
            box.setText(value, false)
            box.setOnClickListener { box.showDropDown() }
            box.setOnFocusChangeListener { _, focus -> if (focus) box.showDropDown() }
            form.addView(box)
        }
        fun AutoCompleteTextView.options(values: List<String>) {
            setAdapter(ArrayAdapter(activity, android.R.layout.simple_dropdown_item_1line, values))
        }
        val model = field("Model", saved.optString("model"))
        model.options(models.keys.toList())
        val effort = field("Thinking level", saved.optString("effort"))
        fun updateLevels() {
            effort.isEnabled = model.text.isNotBlank()
            effort.options(models[model.text.toString().trim()].orEmpty())
        }
        updateLevels()
        model.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {}
            override fun afterTextChanged(s: Editable?) {
                effort.setText("", false)
                updateLevels()
            }
        })
        if (models.isEmpty()) label("Use the CLI default or enter a model ID. Choices appear after the agent connects.")
        val policies = cli.approvals
        val approval = choice("Native command approvals", policies.values.toList(),
            policies.keys.indexOf(saved.optString("approval")))
        val scopes = cli.sandboxes
        val sandbox = if (scopes.isEmpty()) null else choice("Access inside the agent environment",
            scopes.values.toList(), scopes.keys.indexOf(saved.optString("sandbox", "workspace-write")))
        if (sandbox != null) label("Full access lets Codex run commands with all rights of the agent account.")
        val features = saved.optJSONObject("features")
        val controls = linkedMapOf<String, Spinner>()
        val modes = listOf("auto","hive","off","native")
        for ((feature, title) in linkedMapOf("personal_memory" to "Personal notes",
            "brain" to "Shared brain", "skills" to "Skills", "web_search" to "Web search",
            "browser" to "Browser", "secrets" to "Vault")) {
            val native = cli.supportsNative(feature)
            controls[feature] = choice(title, listOf("Auto (HiveMind)", "HiveMind", "Off", "Native")
                .take(if (native) 4 else 3), modes.indexOf(features?.optString(feature) ?: "auto"))
        }
        label("Sign in on the worker. Changes apply after the current turn.")
        readProfile = {
            val overrides = JSONObject()
            for ((name, spinner) in controls) if (spinner.selectedItemPosition > 0)
                overrides.put(name, modes[spinner.selectedItemPosition])
            JSONObject().put("engine", key).put("model", model.text.toString().trim())
                .put("effort", effort.text.toString().trim()).put("features", overrides)
                .put("approval", policies.keys.elementAt(approval.selectedItemPosition))
                .apply { if (sandbox != null) put("sandbox", scopes.keys.elementAt(sandbox.selectedItemPosition)) }
        }
    }
    render()
    engine.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
        override fun onItemSelected(parent: AdapterView<*>?, view: View?, pos: Int, id: Long) = render()
        override fun onNothingSelected(parent: AdapterView<*>?) {}
    }
    val dialog = AlertDialog.Builder(this).setTitle(agent.name + " · Settings")
        .setView(ScrollView(this).apply { addView(form) })
        .setPositiveButton("Save", null).setNegativeButton("Cancel", null).show()
    dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener { button ->
        val profile = readProfile()
        button.isEnabled = false
        io.execute {
            val result = runCatching { api.saveProfile(agent.id, profile) }
            runOnUiThread {
                if (isDestroyed || !dialog.isShowing) return@runOnUiThread
                button.isEnabled = true
                result.onSuccess { dialog.dismiss(); refresh() }.onFailure {
                    Toast.makeText(activity, it.message, Toast.LENGTH_LONG).show()
                }
            }
        }
    }
}

/** A decision is bound to the exact prompt visible when the button was tapped. */
class ApprovalDialog {
    private var key = ""
    private var dialog: AlertDialog? = null

    fun update(activity: Activity, api: ApiClient, io: Executor, agent: ApiClient.Agent?) {
        if (activity.isDestroyed || activity.isFinishing) return
        val pending = agent?.cliStatus?.optJSONObject("approval")
        val next = if (pending == null) "" else pending.optString("task") + ":" + pending.optString("id")
        if (key == next) return
        dialog?.dismiss()
        key = next
        if (agent == null || pending == null) return
        fun answer(approved: Boolean) {
            io.execute {
                runCatching { api.answerApproval(agent.id, pending, approved) }.onFailure {
                    activity.runOnUiThread {
                        Toast.makeText(activity, it.message, Toast.LENGTH_LONG).show()
                    }
                }
            }
        }
        dialog = AlertDialog.Builder(activity)
            .setTitle(agent.name + " requests approval")
            .setMessage(pending.getString("detail"))
            .setPositiveButton("Allow once") { _, _ -> answer(true) }
            .setNegativeButton("Deny") { _, _ -> answer(false) }
            .setOnCancelListener { answer(false) }.show()
    }
}
