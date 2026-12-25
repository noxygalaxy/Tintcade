import type { Attributes, HTMLAttributes, Ref } from "react";
import type { MdSwitch } from "@material/web/switch/switch.js";
import type { MdFilledButton } from "@material/web/button/filled-button.js";
import type { MdTextButton } from "@material/web/button/text-button.js";
import type { MdOutlinedButton } from "@material/web/button/outlined-button.js";
import type { MdFilledTonalButton } from "@material/web/button/filled-tonal-button.js";
import type { MdFilledTonalIconButton } from "@material/web/iconbutton/filled-tonal-icon-button.js";

type Control<Element, Props extends keyof Element> = Attributes &
  HTMLAttributes<Element> &
  Partial<Pick<Element, Props>> & { ref?: Ref<Element> };

type ButtonProps = "disabled" | "trailingIcon" | "href" | "target" | "type";

declare module "react" {
  namespace JSX {
    interface IntrinsicElements {
      "md-switch": Control<
        MdSwitch,
        "selected" | "icons" | "showOnlySelectedIcon" | "disabled"
      >;
      "md-filled-button": Control<MdFilledButton, ButtonProps>;
      "md-text-button": Control<MdTextButton, ButtonProps>;
      "md-outlined-button": Control<MdOutlinedButton, ButtonProps>;
      "md-filled-tonal-button": Control<MdFilledTonalButton, ButtonProps>;
      "md-filled-tonal-icon-button": Control<
        MdFilledTonalIconButton,
        "disabled" | "toggle" | "selected"
      >;
    }
  }
}
