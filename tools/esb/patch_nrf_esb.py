#!/usr/bin/env python3
"""Régénère src/v3/esb/nrf_esb.c depuis le nRF5 SDK 17.1.0.

Le pilote ESB du SDK prend l'interruption RADIO et l'interruption logicielle
SWI0. Avec le SoftDevice, la radio n'est prêtée que pendant des créneaux
(timeslot) et son interruption arrive dans le rappel du créneau : ce script
retire tout accès NVIC à la radio et rend les deux traitements appelables.

Usage : tools/esb/patch_nrf_esb.py   (depuis la racine du dépôt)
"""
import pathlib
import shutil

ROOT = pathlib.Path(__file__).resolve().parents[2]
SDK = ROOT / "nRF5_SDK_17.1.0_ddde560/components/proprietary_rf/esb"
OUT = ROOT / "src/v3/esb"

HEADER = """/*
 * Copie du pilote ESB du nRF5 SDK 17.1.0 (components/proprietary_rf/esb),
 * adaptée pour tourner dans les créneaux radio (timeslot) du SoftDevice S113.
 * Le SoftDevice garde la main sur l'interruption RADIO : il la transmet au
 * rappel du créneau, qui appelle nrf_esb_radio_irq_handler(), puis
 * nrf_esb_event_process() tant que nrf_esb_take_event_pending() est vrai.
 * Toutes les fonctions ESB sont appelées depuis ce seul rappel.
 *
 * Changements par rapport au SDK :
 *   - RADIO_IRQHandler renommé nrf_esb_radio_irq_handler ;
 *   - ESB_EVT_IRQHandler renommé nrf_esb_event_process, et l'interruption
 *     logicielle SWI0 n'est plus utilisée (drapeau m_evt_pending) ;
 *   - plus aucun accès NVIC à RADIO_IRQn (priorité, activation, masquage).
 * Régénérer avec tools/esb/patch_nrf_esb.py.
 */
"""

TAIL = """

bool nrf_esb_take_event_pending(void)
{
    bool pending = m_evt_pending;

    m_evt_pending = false;
    return pending;
}
"""


def main():
    src = (SDK / "nrf_esb.c").read_text()

    def rep(old, new, count=1):
        nonlocal src
        found = src.count(old)
        if found != count:
            raise SystemExit(f"motif trouvé {found} fois au lieu de {count} : {old!r}")
        src = src.replace(old, new)

    rep("#define DISABLE_RF_IRQ()      NVIC_DisableIRQ(RADIO_IRQn)",
        "#define DISABLE_RF_IRQ()      do {} while (0)")
    rep("#define ENABLE_RF_IRQ()       NVIC_EnableIRQ(RADIO_IRQn)",
        "#define ENABLE_RF_IRQ()       do {} while (0)")
    rep("    NVIC_ClearPendingIRQ(RADIO_IRQn);\n    NVIC_EnableIRQ(RADIO_IRQn);\n", "", 2)
    rep("NVIC_SetPendingIRQ(ESB_EVT_IRQ);", "m_evt_pending = true;", 6)
    rep("    NVIC_SetPriority(RADIO_IRQn, m_config_local.radio_irq_priority & ESB_IRQ_PRIORITY_MSK);\n"
        "    NVIC_SetPriority(ESB_EVT_IRQ, m_config_local.event_irq_priority & ESB_IRQ_PRIORITY_MSK);\n"
        "    NVIC_EnableIRQ(ESB_EVT_IRQ);\n", "")
    rep("    NVIC_DisableIRQ(ESB_EVT_IRQ);\n", "")
    rep("void RADIO_IRQHandler()", "void nrf_esb_radio_irq_handler(void)")
    rep("void ESB_EVT_IRQHandler(void)", "void nrf_esb_event_process(void)")
    rep("static  uint8_t                     m_tx_payload_buffer[",
        "static volatile bool                m_evt_pending = false;\n"
        "static  uint8_t                     m_tx_payload_buffer[")
    if "NVIC_" in src:
        raise SystemExit("il reste un accès NVIC")

    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "nrf_esb.c").write_text(HEADER + src + TAIL)
    for name in ("nrf_esb_error_codes.h", "nrf_esb_resources.h"):
        shutil.copyfile(SDK / name, OUT / name)

    hdr = (SDK / "nrf_esb.h").read_text()
    marker = "/** @} */"
    idx = hdr.rfind(marker)
    decl = ("/* Ajouts pour les créneaux radio du SoftDevice (src/v3/esb). */\n"
            "void nrf_esb_radio_irq_handler(void);\n"
            "void nrf_esb_event_process(void);\n"
            "bool nrf_esb_take_event_pending(void);\n\n")
    hdr = hdr[:idx] + decl + hdr[idx:]
    (OUT / "nrf_esb.h").write_text(hdr)


if __name__ == "__main__":
    main()
