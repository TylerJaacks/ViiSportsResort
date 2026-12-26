import { h } from 'vue'
import DefaultTheme from 'vitepress/theme'
import Screenshot from './Screenshot.vue'
import SlopNotice from './SlopNotice.vue'
import './style.css'

export default {
  extends: DefaultTheme,
  // The AI disclosure sits above the home page's hero, where it cannot be scrolled past unseen.
  Layout: () => h(DefaultTheme.Layout, null, { 'home-hero-before': () => h(SlopNotice) }),
  enhanceApp({ app }) {
    app.component('Screenshot', Screenshot)
  },
}
